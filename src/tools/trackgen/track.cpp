/***************************************************************************

    file         : track.cpp
    created      : Sun Dec 24 12:14:18 CET 2000
    copyright    : (C) 2000 by Eric Espie
    email        : eric.espie@torcs.org
    version      : $Id: track.cpp 9073 2023-07-02 20:03:08Z iobyte $

 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

/** @file

    @author	<a href=mailto:eric.espie@torcs.org>Eric Espie</a>
    @version	$Id: track.cpp 9073 2023-07-02 20:03:08Z iobyte $
*/

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifndef WIN32
#include <unistd.h>
#endif
#include <cmath>
#include <vector>

#include <robottools.h>
#include <tgfclient.h>
#include <track.h>

#include "ac3d.h"
#include "util.h"

#include "trackgen.h"

struct tTexElt
{
    char *name;
    char *namebump;
    char *nameraceline;
    int mipmap; // Not yet used.
    unsigned int texid;
    tTexElt *next;
};

struct tDispElt
{
    int start;
    int nb;
    Ac3d::Surface::SURF surfType;
    char *name;
    int id;
    tTexElt *texture;
    tDispElt *next;
};

struct tGroup
{
    int nb;
    tDispElt *dispList;
};

static tGroup *Groups;
static int ActiveGroups;
static int GroupNb;

#define LMAX TrackStep

static float *trackvertices;
static float *tracktexcoord;
static unsigned int *trackindices;

static tdble TrackStep = DEFAULT_TRACK_STEP;

#ifndef sqr
#define sqr(x) ((x) * (x))
#endif

// Height of a border's top (for a curb, its outer edge) toStart along it, where
// it is 'width' wide: RtTrackGetBorderHeight(), which RtTrackHeightL() uses for
// the physics too. A border's height changes along the segment when its start
// and end heights differ; a curb whose segment sets "height" and whose widths
// differ is given heights in proportion to its widths when the track is loaded,
// so it keeps the slope of its wide end (a curb that narrows to zero ends in a
// triangle).
static tdble curbHeightAt(tTrackSeg *seg, tdble toStart, tdble width)
{
    if (width < 0.001f)
        return 0.0f;

    return RtTrackGetBorderHeight(seg, toStart);
}

// toStart at the end of a segment: its length on a straight, its arc in a turn
static tdble endToStart(const tTrackSeg *seg)
{
    return seg->type == TR_STR ? seg->length : seg->arc;
}

// A border's height at its start and at its end: the stored values, so that the
// end of one step and the start of the next compare equal (worked out from Kyh
// they can differ in the last digit, which would cap the curb there)
static tdble startHeightOf(const tTrackSeg *seg)
{
    return seg->startHeight != seg->endHeight ? seg->startHeight : seg->height;
}

static tdble endHeightOf(const tTrackSeg *seg)
{
    return seg->startHeight != seg->endHeight ? seg->endHeight : seg->height;
}

// Ground height (without the curb) of a border segment at a local position, the
// plane RtTrackHeightL() uses for a flat border. Curb points are built from it
// rather than from RtTrackHeightL(), which for a side segment narrower than
// 'toRight' (tapered borders) walks off to the neighbouring segment.
static tdble groundHeightAt(const tTrackSeg *seg, tdble toStart, tdble toRight)
{
    return seg->vertex[TR_SR].z + toStart * seg->Kzl + toRight * tan(seg->angle[TR_XS] + toStart * seg->Kzw);
}

// The height of the track at a Local position as trackgen builds it: the physics'
// height (RtTrackHeightL()) without a curb inside a plan border (experimental),
// whose run-off is built flat under it, the curb on top (see Run-off curbs)
static tdble trackHeightL(tTrkLocPos *p)
{
    return RtTrackHeightL(p) - RtTrackRunoffCurbHeightL(p);
}

// Whether a border step is a plan border with a curb inside it (experimental,
// TRK_ATT_CURBSWIDTH): a run-off with a curb at its inner edge, next to the road
static bool hasRunoffCurb(const tTrackSeg *seg, tSegType2 borderType)
{
    return seg != nullptr && seg->type2 == borderType && seg->style == TR_PLAN && seg->curbSurface != nullptr &&
           (seg->curbStartWidth > 0 || seg->curbEndWidth > 0);
}

// The places along a border step (toStart) between its start and its end where
// the border strips are built, and how far apart they are along the main segment
// mseg (m), for the texture
static void borderSteps(const tTrackSeg *seg, const tTrackSeg *mseg, std::vector<tdble> &steps, tdble &stepLength)
{
    steps.clear();
    switch (seg->type)
    {
    case TR_STR:
        stepLength = LMAX;
        for (tdble ts = LMAX; ts < seg->length; ts += LMAX)
            steps.push_back(ts);
        break;
    case TR_LFT:
    {
        const tdble step = LMAX / (mseg->radiusr);
        stepLength = step * mseg->radius;
        tdble anz = seg->angle[TR_ZS] + step;
        for (tdble ts = step; anz < seg->angle[TR_ZE]; ts += step, anz += step)
            steps.push_back(ts);
        break;
    }
    case TR_RGT:
    {
        const tdble step = LMAX / (mseg->radiusl);
        stepLength = step * mseg->radius;
        tdble anz = seg->angle[TR_ZS] - step;
        for (tdble ts = step; anz > seg->angle[TR_ZE]; ts += step, anz -= step)
            steps.push_back(ts);
        break;
    }
    }
}

/*
 * Road lanes (experimental: Terrain Generation's "road lanes", as the track editor's
 * 3D view builds the road). A road whose width changes is stretched over each
 * triangle of its strip on its own, so a line painted along it (the center line,
 * the asphalt's grain) runs parallel to one edge in one triangle and to the other in
 * the next, and zigzags. Built in lanes side by side, each between two lines across
 * the road at fractions of its width, the lines are lines of the texture, so a line
 * painted on one stays straight; with an even number of lanes the middle is one of
 * them. The whole road is built in lanes, whether or not a segment's width changes.
 */
static const int MAX_ROAD_LANES = 16;

/* how many lanes the road is built in: 1 when "road lanes" isn't set or is less than 2 */
static int roadLanesOf(void *TrackHandle)
{
    const int lanes = (int)GfParmGetNum(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_ROADLANES, nullptr, 1);

    return lanes < 2 ? 1 : MIN(lanes, MAX_ROAD_LANES);
}

/* the road's point toRight from its right edge, toStart along the main segment seg */
static void lanePointAt(tTrackSeg *seg, tdble toStart, tdble toRight, float p[3])
{
    tTrkLocPos pos;
    tdble x, y;

    memset(&pos, 0, sizeof(pos));
    pos.seg = seg;
    pos.type = TR_LPOS_MAIN;
    pos.toStart = toStart;
    pos.toRight = toRight;
    RtTrackLocal2Global(&pos, &x, &y, TR_TORIGHT);
    p[0] = x;
    p[1] = y;
    p[2] = trackHeightL(&pos);
}

/* how far the center line is from the main segment seg's right edge, toStart along
   it: with variable track width the halves either side of it can differ (see
   rightHalf), else it's halfway across */
static tdble centerToRight(tTrackSeg *seg, tdble toStart)
{
    if (seg->rightHalf > 0)
        return seg->rightHalf - seg->Kyi * toStart;

    return RtTrackGetWidth(seg, toStart) / 2;
}

/* how far line k of the road's lanes is from its right edge, toStart along seg:
   with an even number of lanes, half the lines share out the right half and half
   the left, so the middle line is the center line (with variable track width it
   needn't be halfway between the edges); with an odd number, at even fractions of
   the width. As the track editor's 3D view has them. */
static tdble laneToRight(tTrackSeg *seg, tdble toStart, int k, int lanes)
{
    const tdble width = RtTrackGetWidth(seg, toStart);

    if (k == 0)
        return 0;
    if (k == lanes)
        return width;
    const tdble center = centerToRight(seg, toStart);
    if (lanes % 2 != 0 || center == width / 2)
        return (tdble)k / lanes * width;
    const int half = lanes / 2;
    const tdble right = MAX((tdble)0, MIN(width, center));

    return k <= half ? right * k / half : right + (width - right) * (k - half) / half;
}

/* how long a line across the road, fraction of its width from its right edge, is in seg, m */
static double laneLineLength(tTrackSeg *seg, tdble fraction)
{
    const int pieces = 16;
    const tdble total = endToStart(seg);
    double length = 0;
    float last[3], p[3];

    for (int j = 0; j <= pieces; j++)
    {
        const tdble at = total * j / pieces;
        lanePointAt(seg, at, fraction * RtTrackGetWidth(seg, at), p);
        if (j > 0)
            length += hypot(p[0] - last[0], p[1] - last[1]);
        memcpy(last, p, sizeof(last));
    }

    return length;
}

/* whether the triangle left, right, next is wound as the road's are (not folded over), seen from above */
static bool laneFacesUp(const float *left, const float *right, const float *next)
{
    const double ax = right[0] - left[0], ay = right[1] - left[1];
    const double bx = next[0] - left[0], by = next[1] - left[1];

    return ax * by - ay * bx > 0;
}

/* the positions along the main segment seg where trackgen adds the road's points between its ends */
static void mainSteps(tTrackSeg *seg, tdble lmax, std::vector<tdble> &steps)
{
    steps.clear();
    switch (seg->type)
    {
    case TR_STR:
        for (tdble at = lmax; at < seg->length; at += lmax)
            steps.push_back(at);
        break;
    case TR_LFT:
    {
        const tdble step = lmax / seg->radiusr;
        tdble anz = seg->angle[TR_ZS] + step;
        for (tdble at = step; anz < seg->angle[TR_ZE]; at += step, anz += step)
            steps.push_back(at);
        break;
    }
    case TR_RGT:
    {
        const tdble step = lmax / seg->radiusl;
        tdble anz = seg->angle[TR_ZS] - step;
        for (tdble at = step; anz > seg->angle[TR_ZE]; at += step, anz -= step)
            steps.push_back(at);
        break;
    }
    }
}

static void initPits(tTrack *theTrack, void *TrackHandle, tTrackPitInfo *pits)
{
    tTrackSeg *curMainSeg;
    tTrackSeg *curPitSeg = nullptr;
    tTrackSeg *pitBuildingsStart = nullptr;
    const char *segName;
    tTrkLocPos curPos;
    int i;
    bool found = false;
    bool changeSeg = false;
    tdble offset = 0;
    tdble mainWidth = 0;
    tTrackSeg *pitBorderSeg = nullptr; // border between track and pit lane, if any
    tdble toStart = 0;
    static char path2[256];

    sprintf(path2, "%s/%s", TRK_SECT_MAIN, TRK_SECT_PITS);

    // In TR_PIT_NO_BUILDING, the pit positions are located exactly the same,
    // as in the TR_PIT_ON_TRACK_SIDE. It differs only later, showing/not showing
    // the buildings.
    switch (pits->type)
    {
    case TR_PIT_ON_TRACK_SIDE:
    case TR_PIT_NO_BUILDING:
        pits->driversPitsNb = MIN(pits->nPitSeg, pits->nMaxPits);
        pits->driversPits = (tTrackOwnPit *)calloc(pits->driversPitsNb, sizeof(tTrackOwnPit));

        curPos.type = TR_TOMIDDLE;
        // TR_LPOS_MAIN; //NB: TR_LPOS_MAIN not handled by RtTrackLocal2Global!

        segName = GfParmGetStr(TrackHandle, path2, TRK_ATT_BUILDINGS_START, nullptr);
        if (segName != 0)
        {
            pitBuildingsStart = theTrack->seg;
            found = false;
            for (i = 0; i <= theTrack->nseg; i++)
            {
                if (!strcmp(segName, pitBuildingsStart->name))
                {
                    found = true;
                }
                else if (found)
                {
                    pitBuildingsStart = pitBuildingsStart->next;
                    break;
                }
                pitBuildingsStart = pitBuildingsStart->prev;
            }

            if (!found)
            {
                pitBuildingsStart = nullptr;
            }
        }

        if (pitBuildingsStart == nullptr)
        {
            if (pits->pitStart == nullptr)
            {
                GfLogError("Can't find pit start\n");
                exit(1);
            }
            pitBuildingsStart = pits->pitStart;
        }

        curMainSeg = pitBuildingsStart->prev;

        changeSeg = true;
        offset = 0;
        toStart = 0;
        i = 0;
        while (i < pits->driversPitsNb)
        {
            if (changeSeg)
            {
                changeSeg = false;
                pitBorderSeg = nullptr;
                curMainSeg = curMainSeg->next;

                switch (pits->side)
                {
                case TR_RGT:
                    curPitSeg = curMainSeg->rside;
                    if (curPitSeg->rside)
                    {
                        pitBorderSeg = curPitSeg;
                        curPitSeg = curPitSeg->rside;
                    }
                    break;

                case TR_LFT:
                    curPitSeg = curMainSeg->lside;
                    if (curPitSeg->lside)
                    {
                        pitBorderSeg = curPitSeg;
                        curPitSeg = curPitSeg->lside;
                    }
                    break;
                }

                curPos.seg = curMainSeg;
                if (toStart >= curMainSeg->length)
                {
                    toStart -= curMainSeg->length;
                    changeSeg = true;
                    continue;
                }
            } // if changeSeg

            /* Not the real position but the start and border one
             * instead of center */
            // RtTrackLocal2Global expects toStart as a length in meters for straight,
            // and as an angle in radian for curves
            // TODO(kilo)
            // Proper handling of this should enable non-linear pitlanes.
            // Postponed after 2.0
#if 0
                tdble pitCenter = toStart + pits->len / 2.0;
                switch(curMainSeg->type) {
                    case TR_STR:
                        pits->driversPits[i].pos.toStart = pitCenter;
                        break;

                    case TR_LFT:
                    case TR_RGT:
                        pits->driversPits[i].pos.toStart = pitCenter / curMainSeg->radius;
                        break;
                }
#endif
            // TODO(kilo) get rid of following line when above feature is ready
            curPos.toStart = toStart;

            // The border may be tapered, so measure it at this pit rather than
            // using its (minimum) width. Sampled at the same toStart as the side.
            offset = pitBorderSeg ? RtTrackGetWidth(pitBorderSeg, toStart) : 0;
            // the track's width there (variable track width): toStart is in meters
            mainWidth = RtTrackGetWidth(curMainSeg, curMainSeg->type == TR_STR ? toStart : toStart / curMainSeg->radius);

            switch (pits->side)
            {
            case TR_RGT:
                curPos.toRight = -offset - RtTrackGetWidth(curPitSeg, toStart);
                curPos.toLeft = mainWidth - curPos.toRight;
                curPos.toMiddle = -mainWidth / 2.0 + curPos.toRight;
                break;

            case TR_LFT:
                curPos.toLeft = -offset - RtTrackGetWidth(curPitSeg, toStart);
                curPos.toRight = mainWidth - curPos.toLeft;
                curPos.toMiddle = mainWidth / 2.0 - curPos.toLeft;
                break;
            }

            memcpy(&(pits->driversPits[i].pos), &curPos, sizeof(curPos));
            toStart += pits->len;
            if (toStart >= curMainSeg->length)
            {
                toStart -= curMainSeg->length;
                changeSeg = true;
            }

            i++;

        } // while i
        break;

    case TR_PIT_ON_SEPARATE_PATH:
        break;

    case TR_PIT_NONE:
        break;
    }
}

/** Bug fix:
    If width of border decreased, additional vertices are needed to avoid missing surfaces
    Implementation:
    Compares old end vertices and new start vertices, set startNeeded if one is different
**/
#define PIT_HEIGHT 5.0
#define PIT_DEEP 10.0
#define PIT_TOP 0.2

// True when a barrier's end cap, from (x1, y1) to (x2, y2), lies in one of the
// end walls of the pit building: the barrier stops where the building starts,
// and a cap inside the building's wall only flickers against it.
static bool capInPitWall(const tTrackPitInfo *pits, tdble x1, tdble y1, tdble x2, tdble y2, tdble height)
{
    if (pits->type != TR_PIT_ON_TRACK_SIDE || pits->driversPitsNb == 0 || pits->driversPits == nullptr || height > PIT_HEIGHT)
        return false;

    for (int wall = 0; wall < 2; wall++)
    {
        // where the walls are drawn: at the first pit, and a pit length after the last
        const tTrackOwnPit &pit = pits->driversPits[wall == 0 ? 0 : pits->driversPitsNb - 1];
        tTrkLocPos pos = pit.pos;
        tdble x, y;
        t3Dd normvec;

        RtTrackLocal2Global(&pos, &x, &y, pos.type);
        RtTrackSideNormalG(pos.seg, x, y, pits->side, &normvec);

        if (wall == 1)
        {
            if (pits->side == TR_RGT)
            {
                x += pits->len * normvec.y;
                y -= pits->len * normvec.x;
            }
            else
            {
                x -= pits->len * normvec.y;
                y += pits->len * normvec.x;
            }
        }

        // the wall goes from PIT_TOP in front of the pit to PIT_DEEP behind it
        bool inside = true;
        const tdble px[2] = { x1, x2 };
        const tdble py[2] = { y1, y2 };

        for (int k = 0; k < 2 && inside; k++)
        {
            const tdble dx = px[k] - x;
            const tdble dy = py[k] - y;
            const tdble across = dx * normvec.y - dy * normvec.x;
            const tdble along = -(dx * normvec.x + dy * normvec.y);

            if (std::fabs(across) > 0.01 || along < -PIT_TOP - 0.01 || along > PIT_DEEP + 0.01)
                inside = false;
        }

        if (inside)
            return true;
    }

    return false;
}

int InitScene(tTrack *Track, void *TrackHandle, bool bump, bool raceline, bool bridge)
{
    int i;
    tTrackSeg *seg;
    tTrackSeg *lastSeg = nullptr;
    tTrackSeg *mseg;
    int nbvert;
    tdble width;
    tdble anz, ts = 0;
    tdble radiusr, radiusl;
    tdble step;
    tTrkLocPos trkpos;
    tdble x, y, z;
    tdble x2, y2, z2;
    tdble x3, y3, z3;
    bool startNeeded;

    tdble xprev = 0;
    tdble yprev = 0;

    tDispElt *aDispElt = nullptr;
    unsigned int prevTexId;
    unsigned int curTexId = 0;
    int curTexType = 0;
    int curTexLink = 0;
    tdble curTexOffset = 0;
    tdble curTexSeg;
    tdble curTexSize = 0;
    tdble curHeight;
    Ac3d::Surface::SURF prevSurfType = Ac3d::Surface::PolygonSingleSidedSmooth;
    Ac3d::Surface::SURF curSurfType = Ac3d::Surface::PolygonSingleSidedSmooth; // shaded single sided polygon
    tTexElt *texList = nullptr;
    tTexElt *curTexElt = nullptr;
    tTrackBarrier *curBarrier;
    tdble texLen;
    tdble texStep;
    tdble texMaxT = 0;
    tTrackPitInfo *pits;
    static int GenTexId = 1;
    tdble runninglentgh;

    tdble tmWidth = Track->graphic.turnMarksInfo.width;
    tdble tmHeight = Track->graphic.turnMarksInfo.height;
    tdble tmVSpace = Track->graphic.turnMarksInfo.vSpace;
    tdble tmHSpace = Track->graphic.turnMarksInfo.hSpace;
    char buf[256];
    bool hasBorder;
    tDispElt *theCurDispElt = nullptr;
    char sname[256];
    //	float		dmax = 0;

#define LG_STEP_MAX 50.0

    printf("++++++++++++ Track ++++++++++++\n");
    printf("name      = %s\n", Track->name);
    printf("authors   = %s\n", Track->authors);
    printf("filename  = %s\n", Track->filename);
    printf("nseg      = %d\n", Track->nseg);
    printf("version   = %d\n", Track->version);
    printf("length    = %f\n", Track->length);
    printf("width     = %f\n", Track->width);
    printf("pits segs = %d\n", Track->pits.nPitSeg);
    printf("pits      = %d\n", Track->pits.nMaxPits);
    printf("XSize     = %f\n", Track->max.x);
    printf("YSize     = %f\n", Track->max.y);
    printf("ZSize     = %f\n", Track->max.z);

    tdble delatx = Track->seg->next->vertex[TR_SL].x - Track->seg->vertex[TR_EL].x;
    tdble delaty = Track->seg->next->vertex[TR_SL].y - Track->seg->vertex[TR_EL].y;
    tdble delatz = Track->seg->next->vertex[TR_SL].z - Track->seg->vertex[TR_EL].z;
    tdble delata = Track->seg->next->angle[TR_ZS] - Track->seg->angle[TR_ZE];
    NORM_PI_PI(delata);

    printf("Delta X   = %f\n", delatx);
    printf("Delta Y   = %f\n", delaty);
    printf("Delta Z   = %f\n", delatz);
    printf("Delta Ang = %f (%f)\n", delata, RAD2DEG(delata));

    /*     if ((fabs(delatx) > 1.0) || (fabs(delaty) > 1.0) || (fabs(delatz) > 1.0)) { */
    /* 	exit(0); */
    /*     } */

    Groups = (tGroup *)calloc(Track->nseg, sizeof(tGroup));
    ActiveGroups = 0;
    GroupNb = Track->nseg;

    width = Track->width;
    // wi2 = width / 2.0; // Never used.

    double rlWidthScale = 1.0;
    double rlOffset = 0.0;

    if (raceline)
    {
        double SideDistExt = GfParmGetNum(TrackHandle, TRK_SECT_MAIN, TRK_ATT_RLEXT, nullptr, 2.0);
        double SideDistInt = GfParmGetNum(TrackHandle, TRK_SECT_MAIN, TRK_ATT_RLINT, nullptr, 2.0);
        rlWidthScale = GfParmGetNum(TrackHandle, TRK_SECT_MAIN, TRK_ATT_RLWIDTHSCALE, nullptr, 1.0);
        rlOffset = (1.0 - 1.0 / rlWidthScale) / 2.0;
        generateRaceLine(Track, SideDistExt, SideDistInt);
    }

    trkpos.type = TR_LPOS_MAIN;

#define SETTEXTURE(texname, texnamebump, texnameraceline, _mipmap)                                                  \
    do                                                                                                              \
    {                                                                                                               \
        int found = 0;                                                                                              \
        curTexElt = texList;                                                                                        \
        if (curTexElt == nullptr)                                                                                   \
        {                                                                                                           \
            curTexElt = (tTexElt *)calloc(1, sizeof(tTexElt));                                                      \
            curTexElt->next = curTexElt;                                                                            \
            texList = curTexElt;                                                                                    \
            curTexElt->name = strdup(texname);                                                                      \
            curTexElt->namebump = strdup(texnamebump);                                                              \
            curTexElt->nameraceline = strdup(texnameraceline);                                                      \
            curTexElt->mipmap = _mipmap;                                                                            \
            curTexElt->texid = GenTexId++;                                                                          \
        }                                                                                                           \
        else                                                                                                        \
        {                                                                                                           \
            do                                                                                                      \
            {                                                                                                       \
                curTexElt = curTexElt->next;                                                                        \
                if (strcmp(texname, curTexElt->name) == 0)                                                          \
                {                                                                                                   \
                    found = 1;                                                                                      \
                    break;                                                                                          \
                }                                                                                                   \
            } while (curTexElt != texList);                                                                         \
            if (!found)                                                                                             \
            {                                                                                                       \
                curTexElt = (tTexElt *)calloc(1, sizeof(tTexElt));                                                  \
                curTexElt->next = texList->next;                                                                    \
                texList->next = curTexElt;                                                                          \
                texList = curTexElt;                                                                                \
                curTexElt->name = strdup(texname);                                                                  \
                curTexElt->namebump = strdup(texnamebump);                                                          \
                curTexElt->nameraceline = strdup(texnameraceline);                                                  \
                curTexElt->mipmap = _mipmap;                                                                        \
                curTexElt->texid = GenTexId++;                                                                      \
            }                                                                                                       \
        }                                                                                                           \
        curTexId = curTexElt->texid;                                                                                \
    } while (0)

#define NBELTLIST 1

#define NEWDISPLIST(texchange, _name, _id)                                                                          \
    do                                                                                                              \
    {                                                                                                               \
        if (!bump || (*(curTexElt->namebump) != 0))                                                                 \
        {                                                                                                           \
            if (theCurDispElt != nullptr)                                                                           \
            {                                                                                                       \
                startNeeded = texchange;                                                                            \
                if (theCurDispElt->start != nbvert)                                                                 \
                {                                                                                                   \
                    theCurDispElt->nb = nbvert - theCurDispElt->start;                                              \
                    theCurDispElt = aDispElt = (tDispElt *)malloc(sizeof(tDispElt));                                \
                    aDispElt->start = nbvert;                                                                       \
                    aDispElt->nb = 0;                                                                               \
                    aDispElt->name = strdup(_name);                                                                 \
                    aDispElt->id = _id;                                                                             \
                    aDispElt->texture = curTexElt;                                                                  \
                    aDispElt->surfType = curSurfType;                                                               \
                    if (Groups[_id].nb == 0)                                                                        \
                    {                                                                                               \
                        ActiveGroups++;                                                                             \
                        aDispElt->next = aDispElt;                                                                  \
                        Groups[_id].dispList = aDispElt;                                                            \
                    }                                                                                               \
                    else                                                                                            \
                    {                                                                                               \
                        aDispElt->next = Groups[_id].dispList->next;                                                \
                        Groups[_id].dispList->next = aDispElt;                                                      \
                        Groups[_id].dispList = aDispElt;                                                            \
                    }                                                                                               \
                    Groups[_id].nb++;                                                                               \
                }                                                                                                   \
                else                                                                                                \
                {                                                                                                   \
                    aDispElt->texture = curTexElt;                                                                  \
                    aDispElt->surfType = curSurfType;                                                               \
                }                                                                                                   \
            }                                                                                                       \
            else                                                                                                    \
            {                                                                                                       \
                theCurDispElt = aDispElt = (tDispElt *)malloc(sizeof(tDispElt));                                    \
                aDispElt->start = nbvert;                                                                           \
                aDispElt->nb = 0;                                                                                   \
                aDispElt->name = strdup(_name);                                                                     \
                aDispElt->id = _id;                                                                                 \
                aDispElt->texture = curTexElt;                                                                      \
                aDispElt->surfType = curSurfType;                                                                   \
                aDispElt->next = aDispElt;                                                                          \
                Groups[_id].dispList = aDispElt;                                                                    \
                Groups[_id].nb++;                                                                                   \
                ActiveGroups++;                                                                                     \
            }                                                                                                       \
            /* fprintf(stderr, "%s %d (%s)\n", _name, _id, curTexElt->name); */                                     \
        }                                                                                                           \
    } while (0)

#define CHECKDISPLIST(mat, name, id, off)                                                                           \
    do                                                                                                              \
    {                                                                                                               \
        const char *texname;                                                                                        \
        const char *texnamebump;                                                                                    \
        const char *texnameraceline;                                                                                \
        int mipmap;                                                                                                 \
        static char path_[256];                                                                                     \
        if (Track->version < 4)                                                                                     \
        {                                                                                                           \
            sprintf(path_, "%s/%s/%s", TRK_SECT_SURFACES, TRK_LST_SURF, mat);                                       \
        }                                                                                                           \
        else                                                                                                        \
        {                                                                                                           \
            sprintf(path_, "%s/%s", TRK_SECT_SURFACES, mat);                                                        \
        }                                                                                                           \
        texnamebump = GfParmGetStr(TrackHandle, path_, TRK_ATT_BUMPNAME, "");                                       \
        texnameraceline = GfParmGetStr(TrackHandle, path_, TRK_ATT_RACELINENAME, "raceline.png");                   \
        texname = GfParmGetStr(TrackHandle, path_, TRK_ATT_TEXTURE, "tr-asphalt.png");                              \
        mipmap = (int)GfParmGetNum(TrackHandle, path_, TRK_ATT_TEXMIPMAP, nullptr, 0);                              \
        SETTEXTURE(texname, texnamebump, texnameraceline, mipmap);                                                  \
        if ((curTexId != prevTexId) || (curSurfType != prevSurfType) || startNeeded)                                \
        {                                                                                                           \
            const char *textype;                                                                                    \
            if (bump)                                                                                               \
            {                                                                                                       \
                curTexType = 1;                                                                                     \
                curTexLink = 1;                                                                                     \
                curTexOffset = -off;                                                                                \
                curTexSize = GfParmGetNum(TrackHandle, path_, TRK_ATT_BUMPSIZE, nullptr, 20.0);                     \
            }                                                                                                       \
            else                                                                                                    \
            {                                                                                                       \
                textype = GfParmGetStr(TrackHandle, path_, TRK_ATT_TEXTYPE, "continuous");                          \
                if (strcmp(textype, "continuous") == 0)                                                             \
                    curTexType = 1;                                                                                 \
                else                                                                                                \
                    curTexType = 0;                                                                                 \
                textype = GfParmGetStr(TrackHandle, path_, TRK_ATT_TEXLINK, TRK_VAL_YES);                           \
                if (strcmp(textype, TRK_VAL_YES) == 0)                                                              \
                    curTexLink = 1;                                                                                 \
                else                                                                                                \
                    curTexLink = 0;                                                                                 \
                textype = GfParmGetStr(TrackHandle, path_, TRK_ATT_TEXSTARTBOUNDARY, TRK_VAL_NO);                   \
                if (strcmp(textype, TRK_VAL_YES) == 0)                                                              \
                    curTexOffset = -off;                                                                            \
                else                                                                                                \
                    curTexOffset = 0;                                                                               \
                curTexSize = GfParmGetNum(TrackHandle, path_, TRK_ATT_TEXSIZE, nullptr, 20.0);                      \
            }                                                                                                       \
            prevTexId = curTexId;                                                                                   \
            prevSurfType = curSurfType;                                                                             \
            NEWDISPLIST(true, name, id);                                                                            \
        }                                                                                                           \
    } while (0)

#define CHECKDISPLIST2(texture, mipmap, name, id)                                                                   \
    do                                                                                                              \
    {                                                                                                               \
        char texname[300];                                                                                          \
        sprintf(texname, "%s.png", texture);                                                                        \
        SETTEXTURE(texname, "", "", mipmap);                                                                        \
        if (curTexId != prevTexId)                                                                                  \
        {                                                                                                           \
            prevTexId = curTexId;                                                                                   \
            NEWDISPLIST(true, name, id);                                                                            \
        }                                                                                                           \
    } while (0)

#define CHECKDISPLIST3(texture, mipmap, name, id)                                                                   \
    do                                                                                                              \
    {                                                                                                               \
        SETTEXTURE(texture, "", "", mipmap);                                                                        \
        if (curTexId != prevTexId)                                                                                  \
        {                                                                                                           \
            prevTexId = curTexId;                                                                                   \
            NEWDISPLIST(true, name, id);                                                                            \
        }                                                                                                           \
    } while (0)

#define CLOSEDISPLIST()                                                                                             \
    do                                                                                                              \
    {                                                                                                               \
        theCurDispElt->nb = nbvert - theCurDispElt->start;                                                          \
    } while (0)

#define SETPOINT(t1, t2, x, y, z)                                                                                   \
    do                                                                                                              \
    {                                                                                                               \
        if (*(curTexElt->name) != 0)                                                                                \
        {                                                                                                           \
            tracktexcoord[2 * nbvert] = t1;                                                                         \
            tracktexcoord[2 * nbvert + 1] = t2;                                                                     \
            trackvertices[3 * nbvert] = x;                                                                          \
            trackvertices[3 * nbvert + 1] = y;                                                                      \
            trackvertices[3 * nbvert + 2] = z;                                                                      \
            trackindices[nbvert] = nbvert;                                                                          \
            ++nbvert;                                                                                               \
        }                                                                                                           \
    } while (0)

#define SETPOINT2(t1, t2, x, y, z)                                                                                  \
    do                                                                                                              \
    {                                                                                                               \
        if (*(curTexElt->name) != 0)                                                                                \
        {                                                                                                           \
            tracktexcoord[2 * nbvert] = t1;                                                                         \
            tracktexcoord[2 * nbvert + 1] = t2;                                                                     \
            trackvertices[3 * nbvert] = x;                                                                          \
            trackvertices[3 * nbvert + 1] = y;                                                                      \
            trackvertices[3 * nbvert + 2] = z;                                                                      \
            trackindices[nbvert] = nbvert;                                                                          \
            ++nbvert;                                                                                               \
            printf("x=%f y=%f z=%f  u=%f v=%f\n", (tdble)(x), (tdble)(y), (tdble)(z), (tdble)(t1), (tdble)(t2));    \
        }                                                                                                           \
    } while (0)

    /* Count the number of vertice to allocate */
    nbvert = 0;
    for (i = 0, seg = Track->seg->next; i < Track->nseg; i++, seg = seg->next)
    {
        nbvert++;
        switch (seg->type)
        {
        case TR_STR:
            nbvert += (int)(seg->length / LMAX);
            break;
        case TR_LFT:
            nbvert += (int)(seg->arc * (seg->radiusr) / LMAX);
            break;
        case TR_RGT:
            nbvert += (int)(seg->arc * (seg->radiusl) / LMAX);
            break;
        }
    }

    nbvert++;
    nbvert *= 40;
    // run-off curbs (experimental): two strips a side, two points a place along
    // the border, and a cap at each end of the top
    {
        std::vector<tdble> curbSteps;
        tdble stepLength;
        for (i = 0, seg = Track->seg->next; i < Track->nseg; i++, seg = seg->next)
        {
            for (int side = 0; side < 2; side++)
            {
                tTrackSeg *border = seg->side[side];
                if (!hasRunoffCurb(border, side == TR_SIDE_RGT ? TR_RBORDER : TR_LBORDER))
                    continue;
                borderSteps(border, seg, curbSteps, stepLength);
                nbvert += 2 * 2 * ((int)curbSteps.size() + 2) + 2 * 2;
            }
        }
    }
    // road lanes: each lane's two lines, a point at every place along the track at
    // most, and as many again where a line's point comes twice (see Main track)
    const int roadLanes = roadLanesOf(TrackHandle);
    if (roadLanes > 1)
    {
        int stationsNb = 1;
        std::vector<tdble> laneSteps;
        for (i = 0, seg = Track->seg->next; i < Track->nseg; i++, seg = seg->next)
        {
            mainSteps(seg, LMAX, laneSteps);
            stationsNb += 1 + (int)laneSteps.size();
        }
        nbvert += roadLanes * 4 * (stationsNb + Track->nseg + 1);
    }
    nbvert += 58; /* start bridge */
    nbvert += 12 + 10 * Track->pits.driversPitsNb;
    // TODO: Investigate if this is a feasible solution, nbvert was perviously += 1000.
    nbvert += 10000; /* safety margin */
    printf("=== Indices Array Size   = %d\n", nbvert);
    printf("=== Vertex Array Size    = %d\n", nbvert * 3);
    printf("=== Tex Coord Array Size = %d\n", nbvert * 2);
    trackindices = (unsigned int *)malloc(sizeof(unsigned int) * nbvert);
    trackvertices = (float *)malloc(sizeof(GLfloat) * (nbvert * 3));
    tracktexcoord = (float *)malloc(sizeof(GLfloat) * (nbvert * 2));

    nbvert = 0;

    /* Main track */
    // A continuous texture's v across the main segment s, toStart along it, is
    // measured from the center line, as if the road were the Main Track's width
    // either side of it: this is how far it's moved from the right edge's. So where
    // the halves change, the texture stays put along the center line instead of
    // moving with the right edge (0 on a road of the Main Track's width either side
    // of its center line, as it's always been). A discrete texture's tiles run edge
    // to edge, and the raceline texture is moved across by the racing line: 0.
    auto texShiftAt = [&](tTrackSeg *s, tdble toStart) -> tdble {
        if (raceline || curTexType != 1)
            return 0;
        return (Track->width / 2 - centerToRight(s, toStart)) / curTexSize;
    };

    // Road lanes (experimental): the whole road built in lanes side by side (see
    // roadLanesOf), as the track editor's 3D view builds it. Every line across the
    // road has a point at each segment's start and where trackgen adds the road's
    // points along it, worked out once and shared by the two lanes either side, so
    // they meet without a seam. The road's edges keep all of them, as its borders
    // share them; a line between lanes leaves out those too close together: with
    // "step spacing" "each line", closer than the outside edge's are (so the inside
    // of a turn isn't crowded), and closer than "min step". Each lane's triangles
    // join its two lines, going on along whichever is behind, and start again where
    // the road's strip would (LG_STEP_MAX) and where the texture or its mapping
    // changes. With "texture along" "each line" the texture's u comes from each
    // line's own length from the track's start, else from the center line's.
    if (roadLanes > 1)
    {
        const int lanes = roadLanes;
        const bool eachLine = strcmp(GfParmGetStr(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_STEPSPACING, ""), TRK_VAL_EACHLINE) == 0;
        const double minStep = MAX(0.0, (double)GfParmGetNum(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_MINSTEP, nullptr, 0));
        const bool alongEachLine = strcmp(GfParmGetStr(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_TEXALONG, ""), TRK_VAL_EACHLINE) == 0;
        const int segCount = Track->nseg;

        // the main segments in order, and the places along the track every line has a
        // point at: each segment's start and its steps, and the last one's end
        std::vector<tTrackSeg *> segs;
        std::vector<int> stationSeg;
        std::vector<tdble> stationTs;
        std::vector<int> firstStation(segCount + 1);
        // how far apart the outside edge's points are in each segment, m
        std::vector<double> outsideSpacing(segCount);
        std::vector<tdble> steps;
        for (i = 0, seg = Track->seg->next; i < segCount; i++, seg = seg->next)
        {
            segs.push_back(seg);
            mainSteps(seg, LMAX, steps);
            firstStation[i] = (int)stationTs.size();
            stationSeg.push_back(i);
            stationTs.push_back(0);
            for (tdble at : steps)
            {
                stationSeg.push_back(i);
                stationTs.push_back(at);
            }
            outsideSpacing[i] = MAX(laneLineLength(seg, 0), laneLineLength(seg, 1)) / (steps.size() + 1);
        }
        firstStation[segCount] = (int)stationTs.size();
        stationSeg.push_back(segCount - 1);
        stationTs.push_back(endToStart(segs[segCount - 1]));
        const int stations = (int)stationTs.size();

        // each line's points at the places, and how far along it each is from the track's start
        std::vector<float> points((size_t)(lanes + 1) * stations * 3);
        std::vector<double> fromStart((size_t)(lanes + 1) * stations);
        auto pointOf = [&](int k, int j) -> float * { return &points[((size_t)k * stations + j) * 3]; };
        for (int k = 0; k <= lanes; k++)
        {
            for (int j = 0; j < stations; j++)
            {
                tTrackSeg *s = segs[stationSeg[j]];
                const tdble at = stationTs[j];
                float *p = pointOf(k, j);
                // the track's end is its start, to the bit
                if (j == stations - 1)
                    memcpy(p, pointOf(k, 0), 3 * sizeof(float));
                else if (at == 0 && (k == 0 || k == lanes))
                {
                    const t3Dd &v = s->vertex[k == 0 ? TR_SR : TR_SL];
                    p[0] = v.x;
                    p[1] = v.y;
                    p[2] = v.z;
                }
                else
                    lanePointAt(s, at, laneToRight(s, at, k, lanes), p);
                const size_t f = (size_t)k * stations + j;
                if (j > 0)
                    fromStart[f] = fromStart[f - 1] + hypot(p[0] - pointOf(k, j - 1)[0], p[1] - pointOf(k, j - 1)[1]);
                else
                    fromStart[f] = 0;
            }
        }

        // where a run of triangles starts again: lanes' strips start where the road's
        // would, and a texture that changes, or doesn't go on from the last segment's,
        // starts again
        std::vector<bool> runStarts(segCount);
        double running = 0;
        for (i = 0; i < segCount; i++)
        {
            tTrackSeg *s = segs[i];
            char surfPath[256];
            if (Track->version < 4)
                snprintf(surfPath, sizeof(surfPath), "%s/%s/%s", TRK_SECT_SURFACES, TRK_LST_SURF, s->surface->material);
            else
                snprintf(surfPath, sizeof(surfPath), "%s/%s", TRK_SECT_SURFACES, s->surface->material);
            const bool linked = strcmp(GfParmGetStr(TrackHandle, surfPath, TRK_ATT_TEXLINK, TRK_VAL_YES), TRK_VAL_YES) == 0 &&
                                strcmp(GfParmGetStr(TrackHandle, surfPath, TRK_ATT_TEXSTARTBOUNDARY, TRK_VAL_NO), TRK_VAL_YES) != 0;
            const bool sameSurface = i > 0 && strcmp(s->surface->material, segs[i - 1]->surface->material) == 0;
            runStarts[i] = i == 0 || !sameSurface || !linked || running > LG_STEP_MAX;
            if (runStarts[i])
                running = 0;
            running += s->length;
        }

        // which of each line's points it keeps: all on the road's edges and where a run
        // starts or ends; between lanes, none closer than the spacing asks
        std::vector<bool> keep((size_t)(lanes + 1) * stations);
        for (int k = 0; k <= lanes; k++)
        {
            double last = 0;
            for (int j = 0; j < stations; j++)
            {
                const int si = stationSeg[j];
                const bool runEdge = j == stations - 1 || (stationTs[j] == 0 && runStarts[si]) ||
                                     (j + 1 < stations && stationTs[j + 1] == 0 && runStarts[stationSeg[j + 1]]);
                const double spacing = MAX(eachLine ? outsideSpacing[si] * 0.999 : 0.0, minStep);
                const size_t f = (size_t)k * stations + j;
                keep[f] = k == 0 || k == lanes || runEdge || fromStart[f] - last >= spacing;
                if (keep[f])
                    last = fromStart[f];
            }
        }

        // a lane's point: its texture's u is the center line's length, as the road's
        // strip has it, or with "texture along" "each line" the line's own, from the
        // track's start when the texture goes on from segment to segment, else from
        // where the run starts (which is then the segment's start); its v as the
        // strip has it at the edges: a continuous texture's from the center line (see
        // the strip's), a discrete one's fraction of its tiles across
        // (the run's last place is the next one's first: its texture goes on from this run's)
        auto setLanePoint = [&](int k, int j, int runStart, int runEnd) {
            const bool atRunEnd = j == firstStation[runEnd];
            tTrackSeg *s = segs[atRunEnd ? runEnd - 1 : stationSeg[j]];
            const tdble at = atRunEnd ? endToStart(s) : stationTs[j];
            const tdble fraction = (tdble)k / lanes;
            const float *p = pointOf(k, j);
            const tdble texSeg = (curTexLink ? s->lgfromstart : 0) + curTexOffset;
            const tdble along = at == endToStart(s) ? s->length : (s->type == TR_STR ? at : at * s->radius);
            tdble u, v;
            if (raceline)
            {
                // the raceline texture is a road width long, and moved across by the racing line
                u = (texSeg + along) / s->width;
                v = rlOffset + fraction * (1.0 - 2.0 * rlOffset) + getTexureOffset(s->lgfromstart + along) / rlWidthScale;
            }
            else
            {
                const size_t f = (size_t)k * stations + j;
                const double lineAlong = curTexLink ? fromStart[f] : fromStart[f] - fromStart[(size_t)k * stations + firstStation[runStart]];
                u = (alongEachLine ? lineAlong + curTexOffset : texSeg + along) / curTexSize;
                const tdble w = s->startWidth != s->endWidth ? RtTrackGetWidth(s, at) : RtTrackGetWidth(s, 0);
                if (curTexType != 1)
                    v = fraction * (1.0 + floor(w / curTexSize));
                else if (centerToRight(s, at) == w / 2)
                    v = fraction * (w / curTexSize) + texShiftAt(s, at);
                else
                    v = laneToRight(s, at, k, lanes) / curTexSize + texShiftAt(s, at);
            }
            SETPOINT(u, v, p[0], p[1], p[2]);
        };

        std::vector<int> leftJ, rightJ;
        for (int lane = 0; lane < lanes; lane++)
        {
            char laneName[32];
            snprintf(laneName, sizeof(laneName), "tkMnL%d_", lane);
            prevTexId = 0;
            startNeeded = true;
            int runStart = 0;
            while (runStart < segCount)
            {
                int runEnd = runStart + 1;
                while (runEnd < segCount && !runStarts[runEnd])
                    runEnd++;
                tTrackSeg *first = segs[runStart];
                CHECKDISPLIST(first->surface->material, laneName, runStart, first->lgfromstart);
                NEWDISPLIST(false, laneName, runStart);

                // the lane's left line and its right one, from the run's first place to its last
                const int kl = lane + 1, kr = lane;
                leftJ.clear();
                rightJ.clear();
                for (int j = firstStation[runStart]; j <= firstStation[runEnd]; j++)
                {
                    if (keep[(size_t)kl * stations + j])
                        leftJ.push_back(j);
                    if (keep[(size_t)kr * stations + j])
                        rightJ.push_back(j);
                }

                // the triangles as one strip, its points left and right in turn: going on
                // along one line twice, the other's last point comes again, and that
                // triangle has no area (saveObject leaves it out). The left points are
                // then always even in the strip and the right ones odd, so every triangle
                // is wound as the road's are
                size_t l = 0, r = 0;
                const size_t lEnd = leftJ.size() - 1, rEnd = rightJ.size() - 1;
                setLanePoint(kl, leftJ[0], runStart, runEnd);
                setLanePoint(kr, rightJ[0], runStart, runEnd);
                bool lastLeft = false;
                while (l < lEnd || r < rEnd)
                {
                    bool nextLeft = r >= rEnd || (l < lEnd && leftJ[l + 1] <= rightJ[r + 1]);
                    // where a line has fewer points than the next one on a tight turn, going
                    // on along the one that's further along can fold a triangle over: go on
                    // along the other then
                    if (l < lEnd && r < rEnd)
                    {
                        const float *pl = pointOf(kl, leftJ[l]), *pr = pointOf(kr, rightJ[r]);
                        const float *nl = pointOf(kl, leftJ[l + 1]), *nr = pointOf(kr, rightJ[r + 1]);
                        if (!laneFacesUp(pl, pr, nextLeft ? nl : nr) && laneFacesUp(pl, pr, nextLeft ? nr : nl))
                            nextLeft = !nextLeft;
                    }
                    if (nextLeft)
                    {
                        if (lastLeft)
                            setLanePoint(kr, rightJ[r], runStart, runEnd);
                        l++;
                        setLanePoint(kl, leftJ[l], runStart, runEnd);
                        lastLeft = true;
                    }
                    else
                    {
                        if (!lastLeft)
                            setLanePoint(kl, leftJ[l], runStart, runEnd);
                        r++;
                        setLanePoint(kr, rightJ[r], runStart, runEnd);
                        lastLeft = false;
                    }
                }
                startNeeded = false;
                runStart = runEnd;
            }
        }
    }

    // Otherwise the road as one strip between its edges. Variable track width
    // (version 4): its width changes along a segment, so its left edge is where its
    // width is there, and the texture's tiles across it are worked out again where it
    // does (a continuous texture keeps its scale, a discrete one its tiles from edge
    // to edge), as the track editor's 3D view has them.
    auto texMaxTAt = [&](tdble w) -> tdble {
        if (raceline)
            return 1.0;
        return curTexType == 1 ? w / curTexSize : 1.0 + floor(w / curTexSize);
    };
    // whether the road's width, or where its center line is, changes along seg
    auto variesAlong = [](tTrackSeg *seg) -> bool {
        return seg->startWidth != seg->endWidth || seg->Kyi != 0;
    };
    tdble texShift = 0;
    prevTexId = 0;
    texLen = 0;
    startNeeded = true;
    runninglentgh = 0;
    for (i = 0, seg = Track->seg->next; roadLanes == 1 && i < Track->nseg; i++, seg = seg->next)
    {
        CHECKDISPLIST(seg->surface->material, "tkMn", i, seg->lgfromstart);
        if (!curTexLink)
        {
            curTexSeg = 0;
        }
        else
        {
            curTexSeg = seg->lgfromstart;
        }
        curTexSeg += curTexOffset;

        if (raceline)
        {
            // Required if some smaller than width tiled texture is used.
            curTexSize = seg->width;
        }

        texLen = curTexSeg / curTexSize;
        // the road's width here (the Main Track width when it doesn't change), and
        // where the texture is across it (see texShiftAt)
        texMaxT = texMaxTAt(RtTrackGetWidth(seg, 0));
        texShift = texShiftAt(seg, 0);
        if (startNeeded || (runninglentgh > LG_STEP_MAX))
        {
            NEWDISPLIST(false, "tkMn", i);
            runninglentgh = 0;
            ts = 0;

            double rlto = getTexureOffset(seg->lgfromstart) / rlWidthScale;

            SETPOINT(texLen, texMaxT + texShift - rlOffset + rlto, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
            SETPOINT(texLen, texShift + rlOffset + rlto, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
        }

        switch (seg->type)
        {
        case TR_STR:
            ts = LMAX;
            texStep = LMAX / curTexSize;
            trkpos.seg = seg;
            while (ts < seg->length)
            {
                texLen += texStep;
                trkpos.toStart = ts;

                trkpos.toRight = RtTrackGetWidth(seg, ts);
                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                if (variesAlong(seg))
                {
                    texMaxT = texMaxTAt(trkpos.toRight);
                    texShift = texShiftAt(seg, ts);
                }

                double rlto = getTexureOffset(seg->lgfromstart + ts) / rlWidthScale;

                SETPOINT(texLen, texMaxT + texShift - rlOffset + rlto, x, y, trackHeightL(&trkpos));

                trkpos.toRight = 0;
                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);

                SETPOINT(texLen, texShift + rlOffset + rlto, x, y, trackHeightL(&trkpos));

                ts += LMAX;
            }
            ts = seg->length;
            break;
        case TR_LFT:
            step = LMAX / (seg->radiusr);
            texStep = step * seg->radius / curTexSize;
            anz = seg->angle[TR_ZS] + step;
            ts = step;
            radiusr = seg->radiusr;
            radiusl = seg->radiusl;
            trkpos.seg = seg;
            while (anz < seg->angle[TR_ZE])
            {
                texLen += texStep;
                trkpos.toStart = ts;

                double rlto = getTexureOffset(seg->lgfromstart + ts * seg->radius) / rlWidthScale;
                // the edges' radii here: the right edge drifts by Kyi, the left by
                // Kyl + Kyi (variable track width; 0 otherwise)
                radiusl = seg->radiusl - (seg->Kyl + seg->Kyi) * ts;
                radiusr = seg->radiusr - seg->Kyi * ts;
                /* left */
                trkpos.toRight = RtTrackGetWidth(seg, ts);
                if (variesAlong(seg))
                {
                    texMaxT = texMaxTAt(trkpos.toRight);
                    texShift = texShiftAt(seg, ts);
                }
                SETPOINT(texLen, texMaxT + texShift - rlOffset + rlto, seg->center.x + radiusl * sin(anz), seg->center.y - radiusl * cos(anz), trackHeightL(&trkpos));

                /* right */
                trkpos.toRight = 0;
                SETPOINT(texLen, texShift + rlOffset + rlto, seg->center.x + radiusr * sin(anz), seg->center.y - radiusr * cos(anz), trackHeightL(&trkpos));

                ts += step;
                anz += step;
            }
            ts = seg->arc;
            break;
        case TR_RGT:
            step = LMAX / (seg->radiusl);
            texStep = step * seg->radius / curTexSize;
            anz = seg->angle[TR_ZS] - step;
            ts = step;
            radiusr = seg->radiusr;
            radiusl = seg->radiusl;
            trkpos.seg = seg;
            while (anz > seg->angle[TR_ZE])
            {
                texLen += texStep;
                trkpos.toStart = ts;

                double rlto = getTexureOffset(seg->lgfromstart + ts * seg->radius) / rlWidthScale;
                // the edges' radii here, as in a left curve
                radiusl = seg->radiusl + (seg->Kyl + seg->Kyi) * ts;
                radiusr = seg->radiusr + seg->Kyi * ts;
                /* left */
                trkpos.toRight = RtTrackGetWidth(seg, ts);
                if (variesAlong(seg))
                {
                    texMaxT = texMaxTAt(trkpos.toRight);
                    texShift = texShiftAt(seg, ts);
                }
                SETPOINT(texLen, texMaxT + texShift - rlOffset + rlto, seg->center.x - radiusl * sin(anz), seg->center.y + radiusl * cos(anz), trackHeightL(&trkpos));

                /* right */
                trkpos.toRight = 0;
                SETPOINT(texLen, texShift + rlOffset + rlto, seg->center.x - radiusr * sin(anz), seg->center.y + radiusr * cos(anz), trackHeightL(&trkpos));

                ts += step;
                anz -= step;
            }
            ts = seg->arc;
            break;
        }
        texLen = (curTexSeg + seg->length) / curTexSize;

        double rlto = getTexureOffset(seg->lgfromstart + seg->length) / rlWidthScale;
        if (variesAlong(seg))
        {
            texMaxT = texMaxTAt(RtTrackGetWidth(seg, endToStart(seg)));
            texShift = texShiftAt(seg, endToStart(seg));
        }
        SETPOINT(texLen, texMaxT + texShift - rlOffset + rlto, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
        SETPOINT(texLen, texShift + rlOffset + rlto, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);

        startNeeded = false;
        runninglentgh += seg->length;
    }

    if (raceline)
    {
        CLOSEDISPLIST();
        printf("=== Indices really used = %d\n", nbvert);
        return 0;
    }

    /* Right Border */
    lastSeg = nullptr;
    for (int j = 0; j < 3; j++)
    {
        prevTexId = 0;
        texLen = 0;
        startNeeded = true;
        runninglentgh = 0;
        sprintf(sname, "t%dRB", j);
        for (i = 0, mseg = Track->seg->next; i < Track->nseg; i++, mseg = mseg->next)
        {
            if ((mseg->rside != nullptr) && (mseg->rside->type2 == TR_RBORDER))
            {
                seg = mseg->rside;
                if ((lastSeg && lastSeg->style != seg->style) || mseg->prev->rside->endWidth != seg->startWidth || endHeightOf(mseg->prev->rside) != startHeightOf(seg))
                    startNeeded = true;
                CHECKDISPLIST(seg->surface->material, sname, i, mseg->lgfromstart);
                if (!curTexLink)
                {
                    curTexSeg = 0;
                }
                else
                {
                    curTexSeg = mseg->lgfromstart;
                }
                curTexSeg += curTexOffset;
                texLen = curTexSeg / curTexSize;
                if (startNeeded || (runninglentgh > LG_STEP_MAX))
                {
                    NEWDISPLIST(false, sname, i);
                    runninglentgh = 0;
                    ts = 0;

                    width = RtTrackGetWidth(seg, ts);
                    texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                    switch (seg->style)
                    {
                    case TR_PLAN:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                            SETPOINT(texLen, texMaxT, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                        }
                        break;
                    case TR_CURB:
                        switch (j)
                        {
                        case 0:
                            // Start cap, unless the curb starts with zero width (it starts as a triangle)
                            if (seg->startWidth > 0.0f &&
                                (!mseg->prev->rside || (mseg->prev->rside->type2 != TR_RBORDER) || (mseg->prev->rside->style != TR_CURB) ||
                                (mseg->prev->rside->style == TR_CURB && (mseg->prev->rside->endWidth != seg->startWidth || endHeightOf(mseg->prev->rside) != startHeightOf(seg)))))
                            {
                                SETPOINT(texLen, 0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z - 0.1);
                                SETPOINT(texLen, texMaxT, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                            }
                            SETPOINT(texLen, 0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                            SETPOINT(texLen, texMaxT, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + curbHeightAt(seg, 0, seg->startWidth));
                            break;
                        case 1:
                            SETPOINT(texLen, texMaxT, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + curbHeightAt(seg, 0, seg->startWidth));
                            SETPOINT(texLen, texMaxT, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                            break;
                        case 2:
                            break;
                        }
                        break;
                    case TR_WALL:
                        switch (j)
                        {
                        case 0:
                            SETPOINT(texLen, 0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                            SETPOINT(texLen, .33, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + startHeightOf(seg));
                            break;
                        case 1:
                            SETPOINT(texLen, 0.33, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + startHeightOf(seg));
                            SETPOINT(texLen, 0.66, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + startHeightOf(seg));
                            break;
                        case 2:
                            if (!mseg->prev->rside || (mseg->prev->rside->type2 != TR_RBORDER) || (mseg->prev->rside->style != TR_WALL) ||
                                (mseg->prev->rside->style == TR_WALL && (endHeightOf(mseg->prev->rside) < startHeightOf(seg) || mseg->prev->rside->endWidth < seg->startWidth)))
                            {
                                SETPOINT(texLen - seg->startWidth / curTexSize, 0.66, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + startHeightOf(seg));
                                SETPOINT(texLen - seg->startWidth / curTexSize, 1.00, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                            }
                            SETPOINT(texLen, 0.66, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + startHeightOf(seg));
                            SETPOINT(texLen, 1.0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                            break;
                        }
                        break;
                    case TR_FENCE:
                    case TR_FENCE1:
                    case TR_FENCE2:
                    case TR_PITBUILDING:
                    case TR_NO_BARRIER:
                    case TR_INVISIBLE:
                        // not supported
                        break;
                    }
                }

                switch (seg->type)
                {
                case TR_STR:
                    ts = LMAX;
                    texStep = LMAX / curTexSize;
                    texLen += texStep;
                    trkpos.seg = seg;
                    while (ts < seg->length)
                    {
                        trkpos.toStart = ts;
                        width = RtTrackGetWidth(seg, ts);
                        texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                        switch (seg->style)
                        {
                        case TR_PLAN:
                            if (j == 0)
                            {
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, trackHeightL(&trkpos));
                            }
                            break;
                        case TR_CURB:
                            switch (j)
                            {
                            case 0:
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight));
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight) + curbHeightAt(seg, trkpos.toStart, width));
                                break;
                            case 1:
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight) + curbHeightAt(seg, trkpos.toStart, width));
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight));
                                break;
                            case 2:
                                break;
                            }
                            break;
                        case TR_WALL:
                            switch (j)
                            {
                            case 0:
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));
                                SETPOINT(texLen, 0.33, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                break;
                            case 1:
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.33, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.66, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                break;
                            case 2:
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.66, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                SETPOINT(texLen, 1.0, x, y, trackHeightL(&trkpos));
                                break;
                            }
                            break;
                        case TR_FENCE:
                        case TR_FENCE1:
                        case TR_FENCE2:
                        case TR_PITBUILDING:
                        case TR_NO_BARRIER:
                        case TR_INVISIBLE:
                            // not supported
                            break;
                        }

                        ts += LMAX;
                        texLen += texStep;
                    }
                    ts = seg->length;
                    break;
                case TR_LFT:
                    step = LMAX / (mseg->radiusr);
                    texStep = step * mseg->radius / curTexSize;
                    anz = seg->angle[TR_ZS] + step;
                    ts = step;
                    texLen += texStep;
                    radiusr = seg->radiusr;
                    radiusl = seg->radiusl;
                    trkpos.seg = seg;
                    while (anz < seg->angle[TR_ZE])
                    {
                        trkpos.toStart = ts;
                        width = RtTrackGetWidth(seg, ts);
                        texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                        switch (seg->style)
                        {
                        case TR_PLAN:
                            if (j == 0)
                            {
                                /* left */
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));
                                /* right */
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, trackHeightL(&trkpos));
                            }
                            break;
                        case TR_CURB:
                            switch (j)
                            {
                            case 0:
                                /* left */
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight));
                                /* right */
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight) + curbHeightAt(seg, trkpos.toStart, width));
                                break;
                            case 1:
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight) + curbHeightAt(seg, trkpos.toStart, width));
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight));
                                break;
                            case 2:
                                break;
                            }
                            break;
                        case TR_WALL:
                            switch (j)
                            {
                            case 0:
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));
                                SETPOINT(texLen, 0.33, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                break;
                            case 1:
                                /* left */
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.33, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                /* right */
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.66, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                break;
                            case 2:
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.66, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                SETPOINT(texLen, 1.0, x, y, trackHeightL(&trkpos));
                                break;
                            }
                            break;
                        case TR_FENCE:
                        case TR_FENCE1:
                        case TR_FENCE2:
                        case TR_PITBUILDING:
                        case TR_NO_BARRIER:
                        case TR_INVISIBLE:
                            // not supported
                            break;
                        }

                        ts += step;
                        texLen += texStep;
                        anz += step;
                    }
                    ts = seg->arc;
                    break;
                case TR_RGT:
                    step = LMAX / (mseg->radiusl);
                    texStep = step * mseg->radius / curTexSize;
                    anz = seg->angle[TR_ZS] - step;
                    ts = step;
                    texLen += texStep;
                    radiusr = seg->radiusr;
                    radiusl = seg->radiusl;
                    trkpos.seg = seg;
                    while (anz > seg->angle[TR_ZE])
                    {
                        trkpos.toStart = ts;
                        width = RtTrackGetWidth(seg, ts);
                        texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                        switch (seg->style)
                        {
                        case TR_PLAN:
                            if (j == 0)
                            {
                                /* left */
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));
                                /* right */
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, trackHeightL(&trkpos));
                            }
                            break;
                        case TR_CURB:
                            switch (j)
                            {
                            case 0:
                                /* left */
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight));
                                /* right */
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight) + curbHeightAt(seg, trkpos.toStart, width));
                                break;
                            case 1:
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight) + curbHeightAt(seg, trkpos.toStart, width));
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight));
                                break;
                            case 2:
                                break;
                            }
                            break;
                        case TR_WALL:
                            switch (j)
                            {
                            case 0:
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));
                                SETPOINT(texLen, 0.33, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                break;
                            case 1:
                                /* left */
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.33, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                /* right */
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.66, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                break;
                            case 2:
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.66, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                SETPOINT(texLen, 1.0, x, y, trackHeightL(&trkpos));
                                break;
                            }
                            break;
                        case TR_FENCE:
                        case TR_FENCE1:
                        case TR_FENCE2:
                        case TR_PITBUILDING:
                        case TR_NO_BARRIER:
                        case TR_INVISIBLE:
                            // not supported
                            break;
                        }

                        ts += step;
                        texLen += texStep;
                        anz -= step;
                    }
                    ts = seg->arc;
                    break;
                }
                texLen = (curTexSeg + mseg->length) / curTexSize;

                width = RtTrackGetWidth(seg, ts);
                texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                switch (seg->style)
                {
                case TR_PLAN:
                    if (j == 0)
                    {
                        SETPOINT(texLen, 0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                        SETPOINT(texLen, texMaxT, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                    }
                    break;
                case TR_CURB:
                    switch (j)
                    {
                    case 0:
                        SETPOINT(texLen, 0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                        SETPOINT(texLen, texMaxT, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + curbHeightAt(seg, endToStart(seg), seg->endWidth));
                        // End cap, unless the curb ends with zero width (it ends as a triangle)
                        if (seg->endWidth > 0.0f && mseg->next->rside && ((mseg->next->rside->type2 != TR_RBORDER) || (mseg->next->rside->style != TR_CURB) ||
                            (mseg->next->rside->style == TR_CURB && (mseg->next->rside->startWidth != seg->endWidth || startHeightOf(mseg->next->rside) != endHeightOf(seg)))))
                        {
                            SETPOINT(texLen, 0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z - 0.1);
                            SETPOINT(texLen, texMaxT, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                        }
                        break;
                    case 1:
                        SETPOINT(texLen, texMaxT, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + curbHeightAt(seg, endToStart(seg), seg->endWidth));
                        SETPOINT(texLen, texMaxT, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                        break;
                    case 2:
                        break;
                    }
                    break;
                case TR_WALL:
                    switch (j)
                    {
                    case 0:
                        SETPOINT(texLen, 0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                        SETPOINT(texLen, 0.33, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + endHeightOf(seg));
                        break;
                    case 1:
                        SETPOINT(texLen, 0.33, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + endHeightOf(seg));
                        SETPOINT(texLen, 0.66, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + endHeightOf(seg));
                        break;
                    case 2:
                        SETPOINT(texLen, 0.66, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + endHeightOf(seg));
                        SETPOINT(texLen, 1.0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                        if (mseg->next->rside && ((mseg->next->rside->type2 != TR_RBORDER) || (mseg->next->rside->style != TR_WALL) ||
                            (mseg->next->rside->style == TR_WALL && (startHeightOf(mseg->next->rside) < endHeightOf(seg) || mseg->next->rside->startWidth < seg->endWidth))))
                        {
                            SETPOINT(texLen + seg->endWidth / curTexSize, 0.66, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + endHeightOf(seg));
                            SETPOINT(texLen + seg->endWidth / curTexSize, 1.00, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                        }
                        break;
                    }
                    break;
                case TR_FENCE:
                case TR_FENCE1:
                case TR_FENCE2:
                case TR_PITBUILDING:
                case TR_NO_BARRIER:
                case TR_INVISIBLE:
                    // not supported
                    break;
                }

                startNeeded = false;
                runninglentgh += seg->length;
                lastSeg = seg;
            }
            else
            {
                startNeeded = true;
                lastSeg = nullptr;
            }
        }
    }

    /* Right Side */
    prevTexId = 0;
    texLen = 0;
    startNeeded = true;
    runninglentgh = 0;
    hasBorder = false;
    lastSeg = nullptr;
    for (i = 0, mseg = Track->seg->next; i < Track->nseg; i++, mseg = mseg->next)
    {
        if ((mseg->rside != nullptr) && ((mseg->rside->type2 == TR_RSIDE) || (mseg->rside->rside != nullptr)))
        {
            seg = mseg->rside;
            if (seg->rside != nullptr)
            {
                seg = seg->rside;
                if (!hasBorder)
                {
                    startNeeded = true;
                    hasBorder = true;
                }
            }
            else
            {
                if (hasBorder)
                {
                    startNeeded = true;
                    hasBorder = false;
                }
            }

            if (!startNeeded)
            {
                tdble d0 = Distance(lastSeg->vertex[TR_EL].x, lastSeg->vertex[TR_EL].y, lastSeg->vertex[TR_EL].z, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                tdble d1 = Distance(lastSeg->vertex[TR_ER].x, lastSeg->vertex[TR_ER].y, lastSeg->vertex[TR_ER].z, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                if ((d0 > 0.01) || (d1 > 0.01))
                    startNeeded = true;
            }

            CHECKDISPLIST(seg->surface->material, "tkRS", i, mseg->lgfromstart);
            if (!curTexLink)
            {
                curTexSeg = 0;
            }
            else
            {
                curTexSeg = mseg->lgfromstart;
            }
            curTexSeg += curTexOffset;
            texLen = curTexSeg / curTexSize;
            if (startNeeded || (runninglentgh > LG_STEP_MAX))
            {
                NEWDISPLIST(false, "tkRS", i);
                runninglentgh = 0;
                ts = 0;

                width = RtTrackGetWidth(seg, ts);
                texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                SETPOINT(texLen, 0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                SETPOINT(texLen, texMaxT, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
            }

            switch (seg->type)
            {
            case TR_STR:
                ts = LMAX;
                texStep = LMAX / curTexSize;
                texLen += texStep;
                trkpos.seg = seg;
                while (ts < seg->length)
                {
                    trkpos.toStart = ts;

                    width = RtTrackGetWidth(seg, ts);
                    texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                    trkpos.toRight = width;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));

                    trkpos.toRight = 0;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, texMaxT, x, y, trackHeightL(&trkpos));

                    ts += LMAX;
                    texLen += texStep;
                }
                ts = seg->length;
                break;
            case TR_LFT:
                step = LMAX / (mseg->radiusr);
                texStep = step * mseg->radius / curTexSize;
                anz = seg->angle[TR_ZS] + step;
                ts = step;
                texLen += texStep;
                radiusr = seg->radiusr;
                radiusl = seg->radiusl;
                trkpos.seg = seg;
                while (anz < seg->angle[TR_ZE])
                {
                    trkpos.toStart = ts;
                    width = RtTrackGetWidth(seg, ts);
                    texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                    /* left */
                    trkpos.toRight = width;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));

                    /* right */
                    trkpos.toRight = 0;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, texMaxT, x, y, trackHeightL(&trkpos));

                    ts += step;
                    texLen += texStep;
                    anz += step;
                }
                ts = seg->arc;
                break;
            case TR_RGT:
                step = LMAX / (mseg->radiusl);
                texStep = step * mseg->radius / curTexSize;
                anz = seg->angle[TR_ZS] - step;
                ts = step;
                texLen += texStep;
                radiusr = seg->radiusr;
                radiusl = seg->radiusl;
                trkpos.seg = seg;
                while (anz > seg->angle[TR_ZE])
                {
                    trkpos.toStart = ts;
                    width = RtTrackGetWidth(seg, ts);
                    texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                    /* left */
                    trkpos.toRight = width;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));

                    /* right */
                    trkpos.toRight = 0;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, texMaxT, x, y, trackHeightL(&trkpos));

                    ts += step;
                    texLen += texStep;
                    anz -= step;
                }
                ts = seg->arc;
                break;
            }
            texLen = (curTexSeg + mseg->length) / curTexSize;

            width = RtTrackGetWidth(seg, ts);
            texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

            SETPOINT(texLen, 0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
            SETPOINT(texLen, texMaxT, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);

            startNeeded = false;
            runninglentgh += seg->length;
            lastSeg = seg;
        }
        else
        {
            startNeeded = true;
        }
    }

    /* Left Border */
    lastSeg = nullptr;
    for (int j = 0; j < 3; j++)
    {
        prevTexId = 0;
        texLen = 0;
        startNeeded = true;
        runninglentgh = 0;
        sprintf(sname, "t%dLB", j);
        for (i = 0, mseg = Track->seg->next; i < Track->nseg; i++, mseg = mseg->next)
        {
            if ((mseg->lside != nullptr) && (mseg->lside->type2 == TR_LBORDER))
            {
                seg = mseg->lside;
                if ((lastSeg && lastSeg->style != seg->style) || mseg->prev->lside->endWidth != seg->startWidth || endHeightOf(mseg->prev->lside) != startHeightOf(seg))
                    startNeeded = true;
                CHECKDISPLIST(seg->surface->material, sname, i, mseg->lgfromstart);
                if (!curTexLink)
                {
                    curTexSeg = 0;
                }
                else
                {
                    curTexSeg = mseg->lgfromstart;
                }
                curTexSeg += curTexOffset;
                texLen = curTexSeg / curTexSize;
                if (startNeeded || (runninglentgh > LG_STEP_MAX))
                {
                    NEWDISPLIST(false, sname, i);
                    runninglentgh = 0;
                    ts = 0;
                    width = RtTrackGetWidth(seg, ts);
                    texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));
                    switch (seg->style)
                    {
                    case TR_PLAN:
                        if (j == 0)
                        {
                            SETPOINT(texLen, texMaxT, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                            SETPOINT(texLen, 0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                        }
                        break;
                    case TR_CURB:
                        switch (j)
                        {
                        case 0:
                            SETPOINT(texLen, texMaxT, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                            SETPOINT(texLen, texMaxT, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + curbHeightAt(seg, 0, seg->startWidth));
                            break;
                        case 1:
                            // Start cap, unless the curb starts with zero width (it starts as a triangle)
                            if (seg->startWidth > 0.0f &&
                                (!mseg->prev->lside || (mseg->prev->lside->type2 != TR_LBORDER) || (mseg->prev->lside->style != TR_CURB) ||
                                (mseg->prev->lside->style == TR_CURB && (mseg->prev->lside->endWidth != seg->startWidth || endHeightOf(mseg->prev->lside) != startHeightOf(seg)))))
                            {
                                SETPOINT(texLen, texMaxT, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                                SETPOINT(texLen, 0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z - 0.1);
                            }
                            SETPOINT(texLen, texMaxT, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + curbHeightAt(seg, 0, seg->startWidth));
                            SETPOINT(texLen, 0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                            break;
                        case 2:
                            break;
                        }
                        break;
                    case TR_WALL:
                       switch (j)
                        {
                        case 0:
                            if (!mseg->prev->lside || (mseg->prev->lside->type2 != TR_LBORDER) || (mseg->prev->lside->style != TR_WALL) ||
                                (mseg->prev->lside->style == TR_WALL && (endHeightOf(mseg->prev->lside) < startHeightOf(seg) || mseg->prev->lside->endWidth < seg->startWidth)))
                            {
                                SETPOINT(texLen - seg->startWidth / curTexSize, 1.00, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                                SETPOINT(texLen - seg->startWidth / curTexSize, 0.66, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + startHeightOf(seg));
                            }
                            SETPOINT(texLen, 1.0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                            SETPOINT(texLen, 0.66, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + startHeightOf(seg));
                            break;
                        case 1:
                            SETPOINT(texLen, 0.66, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + startHeightOf(seg));
                            SETPOINT(texLen, 0.33, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + startHeightOf(seg));
                            break;
                        case 2:
                            SETPOINT(texLen, 0.33, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + startHeightOf(seg));
                            SETPOINT(texLen, 0.0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                            break;
                        }
                        break;
                    case TR_FENCE:
                    case TR_FENCE1:
                    case TR_FENCE2:
                    case TR_PITBUILDING:
                    case TR_NO_BARRIER:
                    case TR_INVISIBLE:
                        // not supported
                        break;
                    }
                }

                switch (seg->type)
                {
                case TR_STR:
                    ts = LMAX;
                    texStep = LMAX / curTexSize;
                    texLen += texStep;
                    trkpos.seg = seg;
                    while (ts < seg->length)
                    {
                        trkpos.toStart = ts;
                        width = RtTrackGetWidth(seg, ts);
                        texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                        switch (seg->style)
                        {
                        case TR_PLAN:
                            if (j == 0)
                            {
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, trackHeightL(&trkpos));
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));
                            }
                            break;
                        case TR_CURB:
                            switch (j)
                            {
                            case 0:
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight));
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight) + curbHeightAt(seg, trkpos.toStart, width));
                                break;
                            case 1:
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight) + curbHeightAt(seg, trkpos.toStart, width));
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight));
                                break;
                            case 2:
                                break;
                            }
                            break;
                        case TR_WALL:
                            switch (j)
                            {
                            case 0:
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 1.0, x, y, trackHeightL(&trkpos));
                                SETPOINT(texLen, 0.66, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                break;
                            case 1:
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.66, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.33, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                break;
                            case 2:
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.33, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                SETPOINT(texLen, 0.0, x, y, trackHeightL(&trkpos));
                                break;
                            }
                            break;
                        case TR_FENCE:
                        case TR_FENCE1:
                        case TR_FENCE2:
                        case TR_PITBUILDING:
                        case TR_NO_BARRIER:
                        case TR_INVISIBLE:
                            // not supported
                            break;
                        }

                        ts += LMAX;
                        texLen += texStep;
                    }
                    ts = seg->length;
                    break;
                case TR_LFT:
                    step = LMAX / (mseg->radiusr);
                    texStep = step * mseg->radius / curTexSize;
                    anz = seg->angle[TR_ZS] + step;
                    ts = step;
                    texLen += texStep;
                    radiusr = seg->radiusr;
                    radiusl = seg->radiusl;
                    trkpos.seg = seg;
                    while (anz < seg->angle[TR_ZE])
                    {
                        trkpos.toStart = ts;
                        width = RtTrackGetWidth(seg, ts);
                        texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                        switch (seg->style)
                        {
                        case TR_PLAN:
                            if (j == 0)
                            {
                                /* left */
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, trackHeightL(&trkpos));
                                /* right */
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));
                            }
                            break;
                        case TR_CURB:
                            switch (j)
                            {
                            case 0:
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight));
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight) + curbHeightAt(seg, trkpos.toStart, width));
                                break;
                            case 1:
                                /* left */
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight) + curbHeightAt(seg, trkpos.toStart, width));
                                /* right */
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight));
                                break;
                            case 2:
                                break;
                            }
                            break;
                        case TR_WALL:
                            switch (j)
                            {
                            case 0:
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 1.0, x, y, trackHeightL(&trkpos));
                                SETPOINT(texLen, 0.66, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                break;
                            case 1:
                                /* left */
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.66, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                /* right */
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.33, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                break;
                            case 2:
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.33, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                SETPOINT(texLen, 0.0, x, y, trackHeightL(&trkpos));
                                break;
                            }
                            break;
                        case TR_FENCE:
                        case TR_FENCE1:
                        case TR_FENCE2:
                        case TR_PITBUILDING:
                        case TR_NO_BARRIER:
                        case TR_INVISIBLE:
                            // not supported
                            break;
                        }

                        ts += step;
                        texLen += texStep;
                        anz += step;
                    }
                    ts = seg->arc;
                    break;
                case TR_RGT:
                    step = LMAX / (mseg->radiusl);
                    texStep = step * mseg->radius / curTexSize;
                    anz = seg->angle[TR_ZS] - step;
                    ts = step;
                    texLen += texStep;
                    radiusr = seg->radiusr;
                    radiusl = seg->radiusl;
                    trkpos.seg = seg;
                    while (anz > seg->angle[TR_ZE])
                    {
                        trkpos.toStart = ts;
                        width = RtTrackGetWidth(seg, ts);
                        texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                        switch (seg->style)
                        {
                        case TR_PLAN:
                            if (j == 0)
                            {
                                /* left */
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, trackHeightL(&trkpos));
                                /* right */
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));
                            }
                            break;
                        case TR_CURB:
                            switch (j)
                            {
                            case 0:
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight));
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight) + curbHeightAt(seg, trkpos.toStart, width));
                                break;
                            case 1:
                                /* left */
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, texMaxT, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight) + curbHeightAt(seg, trkpos.toStart, width));
                                /* right */
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0, x, y, groundHeightAt(seg, trkpos.toStart, trkpos.toRight));
                                break;
                            case 2:
                                break;
                            }
                            break;
                        case TR_WALL:
                            switch (j)
                            {
                            case 0:
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 1.0, x, y, trackHeightL(&trkpos));
                                SETPOINT(texLen, 0.66, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                break;
                            case 1:
                                /* left */
                                trkpos.toRight = width;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.66, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                /* right */
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.33, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                break;
                            case 2:
                                trkpos.toRight = 0;
                                RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                                SETPOINT(texLen, 0.33, x, y, trackHeightL(&trkpos) + RtTrackGetBorderHeight(seg, trkpos.toStart));
                                SETPOINT(texLen, 0.0, x, y, trackHeightL(&trkpos));
                                break;
                            }
                            break;
                        case TR_FENCE:
                        case TR_FENCE1:
                        case TR_FENCE2:
                        case TR_PITBUILDING:
                        case TR_NO_BARRIER:
                        case TR_INVISIBLE:
                            // not supported
                            break;
                        }

                        ts += step;
                        texLen += texStep;
                        anz -= step;
                    }
                    ts = seg->arc;
                    break;
                }
                texLen = (curTexSeg + mseg->length) / curTexSize;

                width = RtTrackGetWidth(seg, ts);
                texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                switch (seg->style)
                {
                case TR_PLAN:
                    if (j == 0)
                    {
                        SETPOINT(texLen, texMaxT, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                        SETPOINT(texLen, 0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                    }
                    break;
                case TR_CURB:
                    switch (j)
                    {
                    case 0:
                        SETPOINT(texLen, texMaxT, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                        SETPOINT(texLen, texMaxT, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + curbHeightAt(seg, endToStart(seg), seg->endWidth));
                        break;
                    case 1:
                        SETPOINT(texLen, texMaxT, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + curbHeightAt(seg, endToStart(seg), seg->endWidth));
                        SETPOINT(texLen, 0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                        // End cap, unless the curb ends with zero width (it ends as a triangle)
                        if (seg->endWidth > 0.0f && mseg->next->lside && ((mseg->next->lside->type2 != TR_LBORDER) || (mseg->next->lside->style != TR_CURB) ||
                            (mseg->next->lside->style == TR_CURB && (startHeightOf(mseg->next->lside) != endHeightOf(seg) || mseg->next->lside->startWidth != seg->endWidth))))
                        {
                            SETPOINT(texLen, texMaxT, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                            SETPOINT(texLen, 0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z - 0.1);
                        }
                        break;
                    case 2:
                        break;
                    }
                    break;
                case TR_WALL:
                    switch (j)
                    {
                    case 0:
                        SETPOINT(texLen, 1.0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                        SETPOINT(texLen, 0.66, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + endHeightOf(seg));
                        if (mseg->next->lside && ((mseg->next->lside->type2 != TR_LBORDER) || (mseg->next->lside->style != TR_WALL) ||
                            (mseg->next->lside->style == TR_WALL && (startHeightOf(mseg->next->lside) < endHeightOf(seg) || mseg->next->lside->startWidth < seg->endWidth))))
                        {
                            SETPOINT(texLen + seg->endWidth / curTexSize, 1.00, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                            SETPOINT(texLen + seg->endWidth / curTexSize, 0.66, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + endHeightOf(seg));
                        }
                        break;
                    case 1:
                        SETPOINT(texLen, 0.66, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + endHeightOf(seg));
                        SETPOINT(texLen, 0.33, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + endHeightOf(seg));
                        break;
                    case 2:
                        SETPOINT(texLen, 0.33, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + endHeightOf(seg));
                        SETPOINT(texLen, 0.0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                        break;
                    }
                    break;
                case TR_FENCE:
                case TR_FENCE1:
                case TR_FENCE2:
                case TR_PITBUILDING:
                case TR_NO_BARRIER:
                case TR_INVISIBLE:
                    // not supported
                    break;
                }

                startNeeded = false;
                runninglentgh += seg->length;
                lastSeg = seg;
            }
            else
            {
                startNeeded = true;
                lastSeg = nullptr;
            }
        }
    }

    /* Run-off curbs (experimental, TRK_ATT_CURBSWIDTH): the curb inside a plan
       border, at its inner edge next to the road, on top of the border, in the
       curb's surface, as the track editor's 3D view builds it: its top, rising from
       the road's edge to the curb's height at its outer edge (j 0), then its face
       down to the run-off (j 1). A curb starting or ending with a width is capped
       there, as a curb border is; one carried on into the next step isn't. */
    {
        std::vector<tdble> curbSteps;
        tdble stepLength = 0;
        curSurfType = Ac3d::Surface::PolygonSingleSidedSmooth;
        for (int side = 0; side < 2; side++)
        {
            const bool right = side == TR_SIDE_RGT;
            const tSegType2 borderType = right ? TR_RBORDER : TR_LBORDER;

            // one cross-section of the curb toStart along the border step s, or (cap)
            // the cap closing its top there: from the road's edge 0.1 m down, so no
            // gap shows, to its outer edge on the run-off
            auto curbSection = [&](tTrackSeg *s, int part, tdble u, tdble toStart, bool cap)
            {
                const tdble end = endToStart(s);
                const tdble t = end > 0 ? toStart / end : 0;
                const tdble w = RtTrackGetWidth(s, toStart);
                const tdble cw = MIN(w, s->curbStartWidth + (s->curbEndWidth - s->curbStartWidth) * t);
                const tdble h = s->curbStartHeight + (s->curbEndHeight - s->curbStartHeight) * t;
                const tdble v = (curTexType == 1 ? cw / curTexSize : 1.0 + floor(cw / curTexSize));
                tdble xi, yi, zi, xo, yo, zo;
                // toRight is measured from the border's right edge: the road is at
                // its left on the right side, at its right on the left side
                trkpos.seg = s;
                trkpos.toStart = toStart;
                trkpos.toRight = right ? w : 0;
                RtTrackLocal2Global(&trkpos, &xi, &yi, TR_TORIGHT);
                zi = trackHeightL(&trkpos);
                trkpos.toRight = right ? w - cw : cw;
                RtTrackLocal2Global(&trkpos, &xo, &yo, TR_TORIGHT);
                zo = trackHeightL(&trkpos);
                if (cap)
                {
                    if (right)
                    {
                        SETPOINT(u, 0, xi, yi, zi - 0.1);
                        SETPOINT(u, v, xo, yo, zo);
                    }
                    else
                    {
                        SETPOINT(u, v, xo, yo, zo);
                        SETPOINT(u, 0, xi, yi, zi - 0.1);
                    }
                }
                else if (part == 0)
                {
                    // the top, its two points left to right
                    if (right)
                    {
                        SETPOINT(u, 0, xi, yi, zi);
                        SETPOINT(u, v, xo, yo, zo + h);
                    }
                    else
                    {
                        SETPOINT(u, v, xo, yo, zo + h);
                        SETPOINT(u, 0, xi, yi, zi);
                    }
                }
                else
                {
                    // the face at its outer edge, down to the run-off
                    if (right)
                    {
                        SETPOINT(u, v, xo, yo, zo + h);
                        SETPOINT(u, v, xo, yo, zo);
                    }
                    else
                    {
                        SETPOINT(u, v, xo, yo, zo);
                        SETPOINT(u, v, xo, yo, zo + h);
                    }
                }
            };

            for (int j = 0; j < 2; j++)
            {
                prevTexId = 0;
                texLen = 0;
                startNeeded = true;
                runninglentgh = 0;
                sprintf(sname, "t%d%sC", j, right ? "R" : "L");
                tTrackSeg *last = nullptr;
                for (i = 0, mseg = Track->seg->next; i < Track->nseg; i++, mseg = mseg->next)
                {
                    seg = mseg->side[side];
                    if (!hasRunoffCurb(seg, borderType))
                    {
                        startNeeded = true;
                        last = nullptr;
                        continue;
                    }
                    // a curb that doesn't carry on from the step before starts here
                    const bool starts = last == nullptr || last->curbEndWidth != seg->curbStartWidth ||
                                        last->curbEndHeight != seg->curbStartHeight;
                    if (starts)
                        startNeeded = true;
                    CHECKDISPLIST(seg->curbSurface->material, sname, i, mseg->lgfromstart);
                    curTexSeg = (curTexLink ? mseg->lgfromstart : 0) + curTexOffset;
                    texLen = curTexSeg / curTexSize;
                    if (startNeeded || (runninglentgh > LG_STEP_MAX))
                    {
                        NEWDISPLIST(false, sname, i);
                        runninglentgh = 0;
                        // the start cap, where the curb starts with a width (else it starts as a point)
                        if (j == 0 && starts && seg->curbStartWidth > 0)
                            curbSection(seg, j, texLen, 0, true);
                        curbSection(seg, j, texLen, 0, false);
                    }
                    borderSteps(seg, mseg, curbSteps, stepLength);
                    texStep = stepLength / curTexSize;
                    for (tdble ts : curbSteps)
                    {
                        texLen += texStep;
                        curbSection(seg, j, texLen, ts, false);
                    }
                    texLen = (curTexSeg + mseg->length) / curTexSize;
                    curbSection(seg, j, texLen, endToStart(seg), false);
                    // the end cap, where the curb doesn't carry on into the next step as it ends
                    tTrackSeg *next = mseg->next->side[side];
                    const bool carriesOn = hasRunoffCurb(next, borderType) && next->curbStartWidth == seg->curbEndWidth &&
                                           next->curbStartHeight == seg->curbEndHeight;
                    if (j == 0 && !carriesOn && seg->curbEndWidth > 0)
                        curbSection(seg, j, texLen, endToStart(seg), true);
                    startNeeded = false;
                    runninglentgh += seg->length;
                    last = seg;
                }
            }
        }
    }

    /* Left Side */
    prevTexId = 0;
    texLen = 0;
    startNeeded = true;
    runninglentgh = 0;
    hasBorder = false;
    lastSeg = nullptr;
    for (i = 0, mseg = Track->seg->next; i < Track->nseg; i++, mseg = mseg->next)
    {
        if ((mseg->lside != nullptr) && ((mseg->lside->type2 == TR_LSIDE) || (mseg->lside->lside != nullptr)))
        {
            seg = mseg->lside;
            if (seg->lside)
            {
                seg = seg->lside;
                if (!hasBorder)
                {
                    startNeeded = true;
                    hasBorder = true;
                }
            }
            else
            {
                if (hasBorder)
                {
                    startNeeded = true;
                    hasBorder = false;
                }
            }

            if (!startNeeded)
            {
                tdble d0 = Distance(lastSeg->vertex[TR_EL].x, lastSeg->vertex[TR_EL].y, lastSeg->vertex[TR_EL].z, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                tdble d1 = Distance(lastSeg->vertex[TR_ER].x, lastSeg->vertex[TR_ER].y, lastSeg->vertex[TR_ER].z, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                if ((d0 > 0.01) || (d1 > 0.01))
                    startNeeded = true;
            }

            CHECKDISPLIST(seg->surface->material, "tkLS", i, mseg->lgfromstart);
            if (!curTexLink)
            {
                curTexSeg = 0;
            }
            else
            {
                curTexSeg = mseg->lgfromstart;
            }
            curTexSeg += curTexOffset;
            texLen = curTexSeg / curTexSize;
            if (startNeeded || (runninglentgh > LG_STEP_MAX))
            {
                NEWDISPLIST(false, "tkLS", i);
                runninglentgh = 0;

                ts = 0;
                width = RtTrackGetWidth(seg, ts);
                texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));
                SETPOINT(texLen, texMaxT, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                SETPOINT(texLen, 0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
            }

            switch (seg->type)
            {
            case TR_STR:
                ts = LMAX;
                texStep = LMAX / curTexSize;
                texLen += texStep;
                trkpos.seg = seg;
                while (ts < seg->length)
                {
                    trkpos.toStart = ts;

                    width = RtTrackGetWidth(seg, ts);
                    texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                    trkpos.toRight = width;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, texMaxT, x, y, trackHeightL(&trkpos));

                    trkpos.toRight = 0;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));

                    ts += LMAX;
                    texLen += texStep;
                }
                ts = seg->length;
                break;
            case TR_LFT:
                step = LMAX / (mseg->radiusr);
                texStep = step * mseg->radius / curTexSize;
                anz = seg->angle[TR_ZS] + step;
                ts = step;
                texLen += texStep;
                radiusr = seg->radiusr;
                radiusl = seg->radiusl;
                trkpos.seg = seg;
                while (anz < seg->angle[TR_ZE])
                {
                    trkpos.toStart = ts;
                    width = RtTrackGetWidth(seg, ts);
                    texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                    /* left */
                    trkpos.toRight = width;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, texMaxT, x, y, trackHeightL(&trkpos));

                    /* right */
                    trkpos.toRight = 0;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));

                    ts += step;
                    texLen += texStep;
                    anz += step;
                }
                ts = seg->arc;
                break;
            case TR_RGT:
                step = LMAX / (mseg->radiusl);
                texStep = step * mseg->radius / curTexSize;
                anz = seg->angle[TR_ZS] - step;
                ts = step;
                texLen += texStep;
                radiusr = seg->radiusr;
                radiusl = seg->radiusl;
                trkpos.seg = seg;
                while (anz > seg->angle[TR_ZE])
                {
                    trkpos.toStart = ts;
                    width = RtTrackGetWidth(seg, ts);
                    texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

                    /* left */
                    trkpos.toRight = width;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, texMaxT, x, y, trackHeightL(&trkpos));

                    /* right */
                    trkpos.toRight = 0;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, 0, x, y, trackHeightL(&trkpos));

                    ts += step;
                    texLen += texStep;
                    anz -= step;
                }
                ts = seg->arc;
                break;
            }
            texLen = (curTexSeg + mseg->length) / curTexSize;

            width = RtTrackGetWidth(seg, ts);
            texMaxT = (curTexType == 1 ? width / curTexSize : 1.0 + floor(width / curTexSize));

            SETPOINT(texLen, texMaxT, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
            SETPOINT(texLen, 0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);

            startNeeded = false;
            runninglentgh += seg->length;
            lastSeg = seg;
        }
        else
        {
            startNeeded = true;
        }
    }

    // where the pits are: the barriers end at the pit building
    pits = &(Track->pits);
    initPits(Track, TrackHandle, pits);

    /* Right Barrier */
    tTrackBarrier *lastBarrier = Track->seg->next->prev->barrier[0];
    curSurfType = Ac3d::Surface::PolygonSingleSidedSmooth;
    for (int j = 0; j < 3; j++)
    {
        prevTexId = 0;
        texLen = 0;
        startNeeded = true;
        runninglentgh = 0;
        sprintf(sname, "B%dRt", j);
        for (i = 0, mseg = Track->seg->next; i < Track->nseg; i++, mseg = mseg->next)
        {
            // Find last side segment
            seg = mseg;
            while (seg->rside)
                seg = seg->rside;

            curBarrier = mseg->barrier[0];

            if (seg->raceInfo & TR_PITBUILD || curBarrier->style == TR_NO_BARRIER || curBarrier->style == TR_INVISIBLE)
            {
                startNeeded = true;
                runninglentgh = 0;
                lastBarrier = curBarrier;
                xprev = 0;
                yprev = 0;
                continue;
            }

            bool startPolygonNeeded = false;

            if (lastBarrier)
            {
                if (lastBarrier->style != curBarrier->style || lastBarrier->width != curBarrier->width || lastBarrier->height != curBarrier->height)
                    startNeeded = true;
                else if (lastBarrier->style == curBarrier->style)
                {
                    if (std::fabs(xprev - seg->vertex[TR_SR].x) > 0.001 || std::fabs(yprev - seg->vertex[TR_SR].y) > 0.001)
                    {
                        startNeeded = true;
                        startPolygonNeeded = true;
                    }
                }
            }

            curSurfType = curBarrier->style == TR_FENCE ? Ac3d::Surface::PolygonDoubleSidedSmooth : Ac3d::Surface::PolygonSingleSidedSmooth;
            CHECKDISPLIST(curBarrier->surface->material, sname, i, 0);

            if (!curTexLink)
            {
                texLen = 0; // edited
            }

            // fence only has one side (j = 0)
            if (curBarrier->style == TR_FENCE && j != 0)
            {
                xprev = seg->vertex[TR_SR].x; // edited
                yprev = seg->vertex[TR_SR].y; // edited
                lastBarrier = curBarrier;
                continue;
            }

            trkpos.seg = seg;
            if (startNeeded || (runninglentgh > LG_STEP_MAX))
            {
                NEWDISPLIST(false, sname, i);
                if (curTexType == 0)
                    texLen = 0;
                runninglentgh = 0;
                xprev = seg->vertex[TR_SR].x; // edited
                yprev = seg->vertex[TR_SR].y; // edited

                switch (curBarrier->style)
                {
                case TR_FENCE:
                    if (j == 0)
                    {
                        SETPOINT(texLen, 0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                        SETPOINT(texLen, 1.0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + curBarrier->height);
                    }
                    break;
                case TR_FENCE1:
                    if (j == 0)
                    {
                        SETPOINT(texLen, 0.0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                        SETPOINT(texLen, 1.0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + curBarrier->height);
                    }
                    else if (j == 2)
                    {
                        SETPOINT(-texLen, 1.0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + curBarrier->height);
                        SETPOINT(-texLen, 0.0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                    }
                    break;
                case TR_FENCE2:
                    if (j == 0)
                    {
                        SETPOINT(texLen, 0.0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                        SETPOINT(texLen, 0.5, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + curBarrier->height);
                    }
                    else if (j == 2)
                    {
                        SETPOINT(texLen, 0.5, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + curBarrier->height);
                        SETPOINT(texLen, 1.0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                    }
                    break;
                case TR_WALL:
                    switch (j)
                    {
                    case 0:
                        SETPOINT(texLen, 0, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                        SETPOINT(texLen, 0.33, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + curBarrier->height);
                        break;
                    case 1:
                        trkpos.toStart = 0;
                        trkpos.toRight = -curBarrier->width;
                        RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                        SETPOINT(texLen, 0.33, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + curBarrier->height);
                        SETPOINT(texLen, 0.66, x, y, seg->vertex[TR_SR].z + curBarrier->height);
                        break;
                    case 2:
                        trkpos.toStart = 0;
                        trkpos.toRight = -curBarrier->width;
                        RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                        if (((mseg->prev->barrier[0]->style != TR_WALL) || (mseg->prev->barrier[0]->height != curBarrier->height) || (mseg->prev->barrier[0]->width != curBarrier->width) || startPolygonNeeded) &&
                            !capInPitWall(pits, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, x, y, curBarrier->height))
                        {
                            SETPOINT(texLen - curBarrier->width / curTexSize, 0.66, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z + curBarrier->height);
                            SETPOINT(texLen - curBarrier->width / curTexSize, 1.00, seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z);
                        }
                        SETPOINT(texLen, 0.66, x, y, seg->vertex[TR_SR].z + curBarrier->height);
                        SETPOINT(texLen, 1.0, x, y, seg->vertex[TR_SR].z);
                        break;
                    }
                    break;
                case TR_CURB:
                case TR_PLAN:
                    // not supported
                    break;
                case TR_PITBUILDING:
                case TR_NO_BARRIER:
                case TR_INVISIBLE:
                    // nothing to do
                    break;
                }
            }
            switch (seg->type)
            {
            case TR_STR:
                ts = LMAX;

                trkpos.seg = seg;
                while (ts < seg->length)
                {
                    trkpos.toStart = ts;
                    trkpos.toRight = 0;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    curHeight = trackHeightL(&trkpos);
                    texStep = sqrt(pow((y - yprev), 2.0f) + pow((x - xprev), 2.0f)) / curTexSize; // new
                    texLen += texStep;                                                            // new
                    xprev = x;                                                                    // new
                    yprev = y;                                                                    // new
                    switch (curBarrier->style)
                    {
                    case TR_FENCE:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 0, x, y, curHeight);
                            SETPOINT(texLen, 1.0, x, y, curHeight + curBarrier->height);
                        }
                        break;
                    case TR_FENCE1:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                            SETPOINT(texLen, 1.0, x, y, curHeight + curBarrier->height);
                        }
                        else if (j == 2)
                        {
                            SETPOINT(-texLen, 1.0, x, y, curHeight + curBarrier->height);
                            SETPOINT(-texLen, 0.0, x, y, curHeight);
                        }
                        break;
                    case TR_FENCE2:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                            SETPOINT(texLen, 0.5, x, y, curHeight + curBarrier->height);
                        }
                        else if (j == 2)
                        {
                            SETPOINT(texLen, 0.5, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 1.0, x, y, curHeight);
                        }
                        break;
                    case TR_WALL:
                        switch (j)
                        {
                        case 0:
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                            SETPOINT(texLen, 0.33, x, y, curHeight + curBarrier->height);
                            break;
                        case 1:
                            SETPOINT(texLen, 0.33, x, y, curHeight + curBarrier->height);
                            trkpos.toRight = -curBarrier->width;
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 0.66, x, y, curHeight + curBarrier->height);
                            break;
                        case 2:
                            trkpos.toRight = -curBarrier->width;
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 0.66, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 1.0, x, y, curHeight);
                            break;
                        }
                        break;
                    case TR_CURB:
                    case TR_PLAN:
                        // not supported
                        break;
                    case TR_PITBUILDING:
                    case TR_NO_BARRIER:
                    case TR_INVISIBLE:
                        // nothing to do
                        break;
                    }

                    ts += LMAX;
                }
                ts = seg->length;
                break;
            case TR_LFT:
                step = LMAX / (mseg->radiusr);
                // texStep = step * mseg->radius / curTexSize; //edited
                anz = seg->angle[TR_ZS] + step;
                ts = step;
                // texLen += texStep;
                radiusr = seg->radiusr;
                trkpos.seg = seg;
                while (anz < seg->angle[TR_ZE])
                {
                    trkpos.toStart = ts;
                    trkpos.toRight = 0;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);

                    curHeight = trackHeightL(&trkpos);
                    texStep = sqrt(pow((y - yprev), 2.0f) + pow((x - xprev), 2.0f)) / curTexSize; // new
                    texLen += texStep;                                                            // new
                    xprev = x;                                                                    // new
                    yprev = y;                                                                    // new
                    switch (curBarrier->style)
                    {
                    case TR_FENCE:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                            SETPOINT(texLen, 1.0, x, y, curHeight + curBarrier->height);
                        }
                        break;
                    case TR_FENCE1:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                            SETPOINT(texLen, 1.0, x, y, curHeight + curBarrier->height);
                        }
                        else if (j == 2)
                        {
                            SETPOINT(-texLen, 1.0, x, y, curHeight + curBarrier->height);
                            SETPOINT(-texLen, 0.0, x, y, curHeight);
                        }
                        break;
                    case TR_FENCE2:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                            SETPOINT(texLen, 0.5, x, y, curHeight + curBarrier->height);
                        }
                        else if (j == 2)
                        {
                            SETPOINT(texLen, 0.5, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 1.0, x, y, curHeight);
                        }
                        break;
                    case TR_WALL:
                        switch (j)
                        {
                        case 0:
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                            SETPOINT(texLen, 0.33, x, y, curHeight + curBarrier->height);
                            break;
                        case 1:
                            SETPOINT(texLen, 0.33, x, y, curHeight + curBarrier->height);
                            trkpos.toRight = -curBarrier->width;
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 0.66, x, y, curHeight + curBarrier->height);
                            break;
                        case 2:
                            trkpos.toRight = -curBarrier->width;
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 0.66, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 1.0, x, y, curHeight);
                            break;
                        }
                        break;
                    case TR_CURB:
                    case TR_PLAN:
                        // not supported
                        break;
                    case TR_PITBUILDING:
                    case TR_NO_BARRIER:
                    case TR_INVISIBLE:
                        // nothing to do
                        break;
                    }

                    ts += step;
                    // removed
                    anz += step;
                }
                ts = seg->arc;
                break;
            case TR_RGT:
                step = LMAX / (mseg->radiusl);
                // removed
                anz = seg->angle[TR_ZS] - step;
                ts = step;
                // removed
                radiusr = seg->radiusr;
                trkpos.seg = seg;
                while (anz > seg->angle[TR_ZE])
                {
                    trkpos.toStart = ts;
                    trkpos.toRight = 0;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);

                    curHeight = trackHeightL(&trkpos);
                    texStep = sqrt(pow((y - yprev), 2.0f) + pow((x - xprev), 2.0f)) / curTexSize; // new
                    texLen += texStep;                                                            // new
                    xprev = x;                                                                    // new
                    yprev = y;                                                                    // new
                    switch (curBarrier->style)
                    {
                    case TR_FENCE:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                            SETPOINT(texLen, 1.0, x, y, curHeight + curBarrier->height);
                        }
                        break;
                    case TR_FENCE1:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                            SETPOINT(texLen, 1.0, x, y, curHeight + curBarrier->height);
                        }
                        else if (j == 2)
                        {
                            SETPOINT(-texLen, 1.0, x, y, curHeight + curBarrier->height);
                            SETPOINT(-texLen, 0.0, x, y, curHeight);
                        }
                        break;
                    case TR_FENCE2:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                            SETPOINT(texLen, 0.5, x, y, curHeight + curBarrier->height);
                        }
                        else if (j == 2)
                        {
                            SETPOINT(texLen, 0.5, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 1.0, x, y, curHeight);
                        }
                        break;
                    case TR_WALL:
                        switch (j)
                        {
                        case 0:
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                            SETPOINT(texLen, 0.33, x, y, curHeight + curBarrier->height);
                            break;
                        case 1:
                            SETPOINT(texLen, 0.33, x, y, curHeight + curBarrier->height);
                            trkpos.toRight = -curBarrier->width;
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 0.66, x, y, curHeight + curBarrier->height);
                            break;
                        case 2:
                            trkpos.toRight = -curBarrier->width;
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 0.66, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 1.0, x, y, curHeight);
                            break;
                        }
                        break;
                    case TR_CURB:
                    case TR_PLAN:
                        // not supported
                        break;
                    case TR_PITBUILDING:
                    case TR_NO_BARRIER:
                    case TR_INVISIBLE:
                        // nothing to do
                        break;
                    }
                    ts += step;
                    anz -= step;
                }
                ts = seg->arc;
                break;
            }
            texStep = sqrt(pow((seg->vertex[TR_ER].y - yprev), 2.0f) + pow((seg->vertex[TR_ER].x - xprev), 2.0f)) / curTexSize; // new
            texLen += texStep;                                                                                                  // edited
            xprev = seg->vertex[TR_ER].x;                                                                                       // new
            yprev = seg->vertex[TR_ER].y;                                                                                       // new
            switch (curBarrier->style)
            {
            case TR_FENCE:
                if (j == 0)
                {
                    SETPOINT(texLen, 0.0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                    SETPOINT(texLen, 1.0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + curBarrier->height);
                }
                break;
            case TR_FENCE1:
                if (j == 0)
                {
                    SETPOINT(texLen, 0.0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                    SETPOINT(texLen, 1.0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + curBarrier->height);
                }
                else if (j == 2)
                {
                    SETPOINT(-texLen, 1.0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + curBarrier->height);
                    SETPOINT(-texLen, 0.0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                }
                break;
            case TR_FENCE2:
                if (j == 0)
                {
                    SETPOINT(texLen, 0.0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                    SETPOINT(texLen, 0.5, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + curBarrier->height);
                }
                else if (j == 2)
                {
                    SETPOINT(texLen, 0.5, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + curBarrier->height);
                    SETPOINT(texLen, 1.0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                }
                break;
            case TR_WALL:
                switch (j)
                {
                case 0:
                    SETPOINT(texLen, 0.0, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                    SETPOINT(texLen, 0.33, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + curBarrier->height);
                    break;
                case 1:
                    SETPOINT(texLen, 0.33, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + curBarrier->height);
                    trkpos.toStart = ts;
                    trkpos.toRight = -curBarrier->width;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, 0.66, x, y, seg->vertex[TR_ER].z + curBarrier->height);
                    break;
                case 2:
                    trkpos.toStart = ts;
                    trkpos.toRight = -curBarrier->width;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, 0.66, x, y, seg->vertex[TR_ER].z + curBarrier->height);
                    SETPOINT(texLen, 1.00, x, y, seg->vertex[TR_ER].z);
                    {
                        tTrackSeg *nextSide = mseg->next;
                        while (nextSide->rside)
                            nextSide = nextSide->rside;
                        const bool endPolygonNeeded = std::fabs(xprev - nextSide->vertex[TR_SR].x) > 0.001 || std::fabs(yprev - nextSide->vertex[TR_SR].y) > 0.001;
                        if (((mseg->next->barrier[0]->style != TR_WALL) || (mseg->next->barrier[0]->height != curBarrier->height) || (mseg->next->barrier[0]->width != curBarrier->width) || endPolygonNeeded) &&
                            !capInPitWall(pits, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, x, y, curBarrier->height))
                        {
                            SETPOINT(texLen + curBarrier->width / curTexSize, 0.66, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z + curBarrier->height);
                            SETPOINT(texLen + curBarrier->width / curTexSize, 1.00, seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z);
                        }
                    }
                    break;
                }
                break;
            case TR_CURB:
            case TR_PLAN:
                // not supported
                break;
            case TR_PITBUILDING:
            case TR_NO_BARRIER:
            case TR_INVISIBLE:
                // nothing to do
                break;
            }
            startNeeded = false;
            runninglentgh += seg->length;
            lastBarrier = curBarrier;
        }
    }

    /* Left Barrier */
    lastBarrier = Track->seg->next->prev->barrier[1];
    curSurfType = Ac3d::Surface::PolygonSingleSidedSmooth;
    for (int j = 0; j < 3; j++)
    {
        prevTexId = 0;
        texLen = 0;
        startNeeded = true;
        runninglentgh = 0;
        sprintf(sname, "B%dLt", j);
        for (i = 0, mseg = Track->seg->next; i < Track->nseg; i++, mseg = mseg->next)
        {
            // Find last side segment
            seg = mseg;
            while (seg->lside)
                seg = seg->lside;

            curBarrier = mseg->barrier[1];

            if (seg->raceInfo & TR_PITBUILD || curBarrier->style == TR_NO_BARRIER || curBarrier->style == TR_INVISIBLE)
            {
                runninglentgh = 0;
                startNeeded = true;
                xprev = 0.0;
                yprev = 0.0;

                continue;
            }
            
            bool startPolygonNeeded = false;

            if (lastBarrier)
            {
                if (lastBarrier->style != curBarrier->style || lastBarrier->width != curBarrier->width || lastBarrier->height != curBarrier->height)
                    startNeeded = true;
                else if (lastBarrier->style == curBarrier->style)
                {
                    tTrackSeg *prevSide = mseg->next;
                    while (prevSide->lside)
                        prevSide = prevSide->lside;
                    startPolygonNeeded = std::fabs(seg->vertex[TR_SL].x - prevSide->vertex[TR_EL].x) > 0.001 || std::fabs(seg->vertex[TR_SL].y - prevSide->vertex[TR_EL].y) > 0.001;
                    startNeeded = true;
                }
            }

            curSurfType = curBarrier->style == TR_FENCE ? Ac3d::Surface::PolygonDoubleSidedSmooth : Ac3d::Surface::PolygonSingleSidedSmooth;
            CHECKDISPLIST(curBarrier->surface->material, sname, i, 0);

            if (!curTexLink)
            {
                texLen = 0;
            }

            // fence only has one side (j = 0)
            if (curBarrier->style == TR_FENCE && j != 0)
            {
                xprev = seg->vertex[TR_SR].x; // edited
                yprev = seg->vertex[TR_SR].y; // edited
                continue;
            }

            trkpos.seg = seg;
            if (startNeeded || (runninglentgh > LG_STEP_MAX))
            {
                NEWDISPLIST(false, sname, i);
                runninglentgh = 0;
                if (curTexType == 0)
                    texLen = 0;
                xprev = seg->vertex[TR_SR].x; // edited
                yprev = seg->vertex[TR_SR].y; // edited

                switch (curBarrier->style)
                {
                case TR_FENCE:
                    if (j == 0)
                    {
                        SETPOINT(texLen, 1.0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + curBarrier->height);
                        SETPOINT(texLen, 0.0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                    }
                    break;
                case TR_FENCE1:
                    if (j == 0)
                    {
                        SETPOINT(texLen, 1.0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + curBarrier->height);
                        SETPOINT(texLen, 0.0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                    }
                    else if (j == 2)
                    {
                        SETPOINT(-texLen, 0.0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                        SETPOINT(-texLen, 1.0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + curBarrier->height);
                    }
                    break;
                case TR_FENCE2:
                    if (j == 0)
                    {
                        SETPOINT(texLen, 0.5, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + curBarrier->height);
                        SETPOINT(texLen, 0.0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                    }
                    else if (j == 2)
                    {
                        SETPOINT(texLen, 1.0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                        SETPOINT(texLen, 0.5, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + curBarrier->height);
                    }
                    break;
                case TR_WALL:
                    switch (j)
                    {
                    case 0:
                        trkpos.toStart = 0;
                        trkpos.toRight = curBarrier->width + RtTrackGetWidth(seg, 0);
                        trkpos.seg = seg;
                        RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                        if (((mseg->prev->barrier[1]->style != TR_WALL) || (mseg->prev->barrier[1]->height != curBarrier->height) || (mseg->prev->barrier[1]->width != curBarrier->width) || startPolygonNeeded) &&
                            !capInPitWall(pits, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, x, y, curBarrier->height))
                        {
                            SETPOINT(texLen - curBarrier->width / curTexSize, 1.00, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                            SETPOINT(texLen - curBarrier->width / curTexSize, 0.66, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + curBarrier->height);
                        }
                        SETPOINT(texLen, 1.0, x, y, seg->vertex[TR_SL].z);
                        SETPOINT(texLen, 0.66, x, y, seg->vertex[TR_SL].z + curBarrier->height);
                        break;
                    case 1:
                        trkpos.toStart = 0;
                        trkpos.toRight = curBarrier->width + RtTrackGetWidth(seg, 0);
                        trkpos.seg = seg;
                        RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                        SETPOINT(texLen, 0.66, x, y, seg->vertex[TR_SL].z + curBarrier->height);
                        SETPOINT(texLen, 0.33, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + curBarrier->height);
                        break;
                    case 2:
                        SETPOINT(texLen, 0.33, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z + curBarrier->height);
                        SETPOINT(texLen, 0.0, seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z);
                        break;
                    }
                    break;
                case TR_CURB:
                case TR_PLAN:
                    // not supported
                    break;
                case TR_PITBUILDING:
                case TR_NO_BARRIER:
                case TR_INVISIBLE:
                    // nothing to do
                    break;
                }
            }
            
            switch (seg->type)
            {
            case TR_STR:
                ts = LMAX;
            
                trkpos.seg = seg;
                while (ts < seg->length)
                {
                    trkpos.toStart = ts;
                    trkpos.toRight = RtTrackGetWidth(seg, ts);
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    curHeight = trackHeightL(&trkpos);
                    texStep = sqrt(pow((y - yprev), 2.0f) + pow((x - xprev), 2.0f)) / curTexSize; // new
                    texLen += texStep;                                                            // new
                    xprev = x;                                                                    // new
                    yprev = y;                                                                    // new
                    switch (curBarrier->style)
                    {
                    case TR_FENCE:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 1.0, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 0, x, y, curHeight);
                        }
                        break;
                    case TR_FENCE1:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 1.0, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                        }
                        else if (j == 2)
                        {
                            SETPOINT(-texLen, 0.0, x, y, curHeight);
                            SETPOINT(-texLen, 1.0, x, y, curHeight + curBarrier->height);
                        }
                        break;
                    case TR_FENCE2:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 0.5, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                        }
                        else if (j == 2)
                        {
                            SETPOINT(texLen, 1.0, x, y, curHeight);
                            SETPOINT(texLen, 0.5, x, y, curHeight + curBarrier->height);
                        }
                        break;
                    case TR_WALL:
                        switch (j)
                        {
                        case 0:
                            trkpos.toRight = curBarrier->width + RtTrackGetWidth(seg, ts);
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 1.0, x, y, curHeight);
                            SETPOINT(texLen, 0.66, x, y, curHeight + curBarrier->height);
                            break;
                        case 1:
                            trkpos.toRight = curBarrier->width + RtTrackGetWidth(seg, ts);
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 0.66, x, y, curHeight + curBarrier->height);
                            trkpos.toRight = RtTrackGetWidth(seg, ts);
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 0.33, x, y, curHeight + curBarrier->height);
                            break;
                        case 2:
                            SETPOINT(texLen, 0.33, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 0, x, y, curHeight);
                            break;
                        }
                        break;
                    case TR_CURB:
                    case TR_PLAN:
                        // not supported
                        break;
                    case TR_PITBUILDING:
                    case TR_NO_BARRIER:
                    case TR_INVISIBLE:
                        // nothing to do
                        break;
                    }
            
                    ts += LMAX;
                }
                ts = seg->length;
                break;
            case TR_LFT:
                step = LMAX / (mseg->radiusr);
            
                anz = seg->angle[TR_ZS] + step;
                ts = step;
            
                radiusl = seg->radiusl;
                trkpos.seg = seg;
                while (anz < seg->angle[TR_ZE])
                {
                    trkpos.toStart = ts;
                    trkpos.toRight = RtTrackGetWidth(seg, ts);
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    curHeight = trackHeightL(&trkpos);
                    texStep = sqrt(pow((y - yprev), 2.0f) + pow((x - xprev), 2.0f)) / curTexSize; // new
                    texLen += texStep;                                                            // new
                    xprev = x;                                                                    // new
                    yprev = y;                                                                    // new
            
                    switch (curBarrier->style)
                    {
                    case TR_FENCE:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 1.0, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 0, x, y, curHeight);
                        }
                        break;
                    case TR_FENCE1:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 1.0, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                        }
                        else if (j == 2)
                        {
                            SETPOINT(-texLen, 0.0, x, y, curHeight);
                            SETPOINT(-texLen, 1.0, x, y, curHeight + curBarrier->height);
                        }
                        break;
                    case TR_FENCE2:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 0.5, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                        }
                        else if (j == 2)
                        {
                            SETPOINT(texLen, 1.0, x, y, curHeight);
                            SETPOINT(texLen, 0.5, x, y, curHeight + curBarrier->height);
                        }
                        break;
                    case TR_WALL:
                        switch (j)
                        {
                        case 0:
                            trkpos.toRight = curBarrier->width + RtTrackGetWidth(seg, ts);
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 1.0, x, y, curHeight);
                            SETPOINT(texLen, 0.66, x, y, curHeight + curBarrier->height);
                            break;
                        case 1:
                            trkpos.toRight = curBarrier->width + RtTrackGetWidth(seg, ts);
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 0.66, x, y, curHeight + curBarrier->height);
                            trkpos.toRight = RtTrackGetWidth(seg, ts);
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 0.33, x, y, curHeight + curBarrier->height);
                            break;
                        case 2:
                            SETPOINT(texLen, 0.33, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 0, x, y, curHeight);
                            break;
                        }
                        break;
                    case TR_CURB:
                    case TR_PLAN:
                        // not supported
                        break;
                    case TR_PITBUILDING:
                    case TR_NO_BARRIER:
                    case TR_INVISIBLE:
                        // nothing to do
                        break;
                    }
            
                    ts += step;
            
                    anz += step;
                }
                ts = seg->arc;
                break;
            case TR_RGT:
                step = LMAX / (mseg->radiusl);
            
                anz = seg->angle[TR_ZS] - step;
                ts = step;
            
                radiusl = seg->radiusl;
                trkpos.seg = seg;
                while (anz > seg->angle[TR_ZE])
                {
                    trkpos.toStart = ts;
                    trkpos.toRight = RtTrackGetWidth(seg, ts);
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    curHeight = trackHeightL(&trkpos);
                    texStep = sqrt(pow((y - yprev), 2.0f) + pow((x - xprev), 2.0f)) / curTexSize; // new
                    texLen += texStep;                                                            // new
                    xprev = x;                                                                    // new
                    yprev = y;                                                                    // new
                    switch (curBarrier->style)
                    {
                    case TR_FENCE:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 1.0, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 0, x, y, curHeight);
                        }
                        break;
                    case TR_FENCE1:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 1.0, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                        }
                        else if (j == 2)
                        {
                            SETPOINT(-texLen, 0.0, x, y, curHeight);
                            SETPOINT(-texLen, 1.0, x, y, curHeight + curBarrier->height);
                        }
                        break;
                    case TR_FENCE2:
                        if (j == 0)
                        {
                            SETPOINT(texLen, 0.5, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 0.0, x, y, curHeight);
                        }
                        else if (j == 2)
                        {
                            SETPOINT(texLen, 1.0, x, y, curHeight);
                            SETPOINT(texLen, 0.5, x, y, curHeight + curBarrier->height);
                        }
                        break;
                    case TR_WALL:
                        switch (j)
                        {
                        case 0:
                            trkpos.toRight = curBarrier->width + RtTrackGetWidth(seg, ts);
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 1.0, x, y, curHeight);
                            SETPOINT(texLen, 0.66, x, y, curHeight + curBarrier->height);
                            break;
                        case 1:
                            trkpos.toRight = curBarrier->width + RtTrackGetWidth(seg, ts);
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 0.66, x, y, curHeight + curBarrier->height);
                            trkpos.toRight = RtTrackGetWidth(seg, ts);
                            RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                            SETPOINT(texLen, 0.33, x, y, curHeight + curBarrier->height);
                            break;
                        case 2:
                            SETPOINT(texLen, 0.33, x, y, curHeight + curBarrier->height);
                            SETPOINT(texLen, 0, x, y, curHeight);
                            break;
                        }
                        break;
                    case TR_CURB:
                    case TR_PLAN:
                        // not supported
                        break;
                    case TR_PITBUILDING:
                    case TR_NO_BARRIER:
                    case TR_INVISIBLE:
                        // nothing to do
                        break;
                    }
            
                    ts += step;
            
                    anz -= step;
                }
                ts = seg->arc;
                break;
            }
            texStep = sqrt(pow((seg->vertex[TR_ER].y - yprev), 2.0f) + pow((seg->vertex[TR_ER].x - xprev), 2.0f)) / curTexSize; // new
            texLen += texStep;                                                                                                  // edited
            xprev = seg->vertex[TR_ER].x;                                                                                       // new
            yprev = seg->vertex[TR_ER].y;

            switch (curBarrier->style)
            {
            case TR_FENCE:
                if (j == 0)
                {
                    SETPOINT(texLen, 1.0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + curBarrier->height);
                    SETPOINT(texLen, 0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                }
                break;
            case TR_FENCE1:
                if (j == 0)
                {
                    SETPOINT(texLen, 1.0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + curBarrier->height);
                    SETPOINT(texLen, 0.0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                }
                else if (j == 2)
                {
                    SETPOINT(-texLen, 0.0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                    SETPOINT(-texLen, 1.0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + curBarrier->height);
                }
                break;
            case TR_FENCE2:
                if (j == 0)
                {
                    SETPOINT(texLen, 0.5, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + curBarrier->height);
                    SETPOINT(texLen, 0.0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                }
                else if (j == 2)
                {
                    SETPOINT(texLen, 1.0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                    SETPOINT(texLen, 0.5, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + curBarrier->height);
                }
                break;
            case TR_WALL:
                switch (j)
                {
                case 0:
                    trkpos.toStart = ts;
                    trkpos.toRight = curBarrier->width + RtTrackGetWidth(seg, ts);
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, 1.0, x, y, seg->vertex[TR_EL].z);
                    SETPOINT(texLen, 0.66, x, y, seg->vertex[TR_EL].z + curBarrier->height);
                    {
                        tTrackSeg *nextSide = mseg->next;
                        while (nextSide->lside)
                            nextSide = nextSide->lside;
                        const bool endPolygonNeeded = std::fabs(seg->vertex[TR_EL].x - nextSide->vertex[TR_SL].x) > 0.001 || std::fabs(seg->vertex[TR_EL].y - nextSide->vertex[TR_SL].y) > 0.001;
                        if (((mseg->next->barrier[1]->style != TR_WALL) || (mseg->next->barrier[1]->height != curBarrier->height) || (mseg->next->barrier[1]->width != curBarrier->width) || endPolygonNeeded) &&
                            !capInPitWall(pits, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, x, y, curBarrier->height))
                        {
                            SETPOINT(texLen + curBarrier->width / curTexSize, 1.00, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                            SETPOINT(texLen + curBarrier->width / curTexSize, 0.66, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + curBarrier->height);
                        }
                    }
                    break;
                case 1:
                    trkpos.toStart = ts;
                    trkpos.toRight = curBarrier->width + RtTrackGetWidth(seg, ts);
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    SETPOINT(texLen, 0.66, x, y, seg->vertex[TR_EL].z + curBarrier->height);
                    SETPOINT(texLen, 0.33, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + curBarrier->height);
                    break;
                case 2:
                    SETPOINT(texLen, 0.33, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z + curBarrier->height);
                    SETPOINT(texLen, 0.0, seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z);
                    break;
                }
                break;
            case TR_CURB:
            case TR_PLAN:
                // not supported
                break;
            case TR_PITBUILDING:
            case TR_NO_BARRIER:
            case TR_INVISIBLE:
                // nothing to do
                break;
            }
            
            startNeeded = false;
            runninglentgh += seg->length;
            lastBarrier = curBarrier;
        }
    }

    if (!bump)
    {
        curSurfType = Ac3d::Surface::PolygonSingleSidedSmooth;

        /* Turn Marks */
        for (i = 0, seg = Track->seg->next; i < Track->nseg; i++, seg = seg->next)
        {
            if (seg->ext)
            {
                t3Dd normvec;
                int nbMarks = seg->ext->nbMarks;
                int *marks = seg->ext->marks;
                int j, k;

                for (j = 0; j < nbMarks; j++)
                {
                    /* find the segment */
                    tdble lgfs = seg->lgfromstart - (tdble)marks[j];
                    if (lgfs < 0)
                    {
                        lgfs += Track->length;
                    }
                    for (k = 0, mseg = Track->seg->next; k < Track->nseg; k++, mseg = mseg->next)
                    {
                        if ((lgfs >= mseg->lgfromstart) && (lgfs < (mseg->lgfromstart + mseg->length)))
                        {
                            break;
                        }
                    }

                    trkpos.toStart = lgfs - mseg->lgfromstart;
                    if (mseg->type != TR_STR)
                    {
                        trkpos.toStart = trkpos.toStart / mseg->radius;
                    }
                    if (seg->type == TR_RGT)
                    {
                        sprintf(buf, "turn%dR", marks[j]);
                        // beyond the road's width there (variable track width)
                        trkpos.toRight = RtTrackGetWidth(mseg, trkpos.toStart) + tmHSpace + tmWidth;
                    }
                    else
                    {
                        sprintf(buf, "turn%dL", marks[j]);
                        trkpos.toRight = -tmHSpace;
                    }
                    trkpos.seg = mseg;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    z = tmVSpace + trackHeightL(&trkpos);
                    if (seg->type == TR_LFT)
                    {
                        RtTrackSideNormalG(mseg, x, y, TR_RGT, &normvec);
                        normvec.x = -normvec.x;
                        normvec.y = -normvec.y;
                    }
                    else
                    {
                        RtTrackSideNormalG(mseg, x, y, TR_LFT, &normvec);
                    }
                    CHECKDISPLIST2(buf, 0, "TuMk", mseg->id);

                    SETPOINT(0.0, 0.0, x, y, z);
                    SETPOINT(1.0, 0.0, x + tmWidth * normvec.x, y + tmWidth * normvec.y, z);
                    SETPOINT(0.0, 1.0, x, y, z + tmHeight);
                    SETPOINT(1.0, 1.0, x + tmWidth * normvec.x, y + tmWidth * normvec.y, z + tmHeight);

                    CHECKDISPLIST2("back-sign", 0, "TuMk", mseg->id);

                    SETPOINT(0.0, 0.0, x + tmWidth * normvec.x, y + tmWidth * normvec.y, z);
                    SETPOINT(1.0, 0.0, x, y, z);
                    SETPOINT(0.0, 1.0, x + tmWidth * normvec.x, y + tmWidth * normvec.y, z + tmHeight);
                    SETPOINT(1.0, 1.0, x, y, z + tmHeight);

                    printf("(%f, %f, %f), (%f, %f, %f)\n", x, y, z, x + tmWidth * normvec.x, y + tmWidth * normvec.y, z + tmHeight);
                }
            }
        }

        /* Start Bridge */
        if (bridge)
        {
            curSurfType = Ac3d::Surface::PolygonSingleSidedSmooth;
            CHECKDISPLIST2("pylon1", 4, "S0Bg", 0);
#define BR_HEIGHT_1 8.0
#define BR_HEIGHT_2 6.0
#define BR_WIDTH_0 2.0
#define BR_WIDTH_1 2.0
            mseg = Track->seg->next;
            if (mseg->rside)
            {
                seg = mseg->rside;
                if (seg->rside)
                {
                    seg = seg->rside;
                }
            }
            else
            {
                seg = mseg;
            }

            x = seg->vertex[TR_SR].x;
            y = seg->vertex[TR_SR].y - 0.1;
            z = seg->vertex[TR_SR].z;

            SETPOINT(0, 0, x, y, z);
            SETPOINT(0, 1, x, y, z + BR_HEIGHT_2);

            x += BR_WIDTH_0;

            SETPOINT(1, 0, x, y, z);
            SETPOINT(1, 1, x, y, z + BR_HEIGHT_2);

            y -= BR_WIDTH_1;

            SETPOINT(2, 0, x, y, z);
            SETPOINT(2, 1, x, y, z + BR_HEIGHT_2);

            x -= BR_WIDTH_0;

            SETPOINT(3, 0, x, y, z);
            SETPOINT(3, 1, x, y, z + BR_HEIGHT_2);

            y += BR_WIDTH_1;

            SETPOINT(4, 0, x, y, z);
            SETPOINT(4, 1, x, y, z + BR_HEIGHT_2);

            NEWDISPLIST(false, "S1Bg", 0);

            if (mseg->lside)
            {
                seg = mseg->lside;
                if (seg->lside)
                {
                    seg = seg->lside;
                }
            }
            else
            {
                seg = mseg;
            }
            x2 = seg->vertex[TR_SL].x;
            y2 = seg->vertex[TR_SL].y + 0.1;
            z2 = seg->vertex[TR_SL].z;

            SETPOINT(0, 1, x2, y2, z + BR_HEIGHT_2);
            SETPOINT(0, 0, x2, y2, z2);

            x2 += BR_WIDTH_0;

            SETPOINT(1, 1, x2, y2, z + BR_HEIGHT_2);
            SETPOINT(1, 0, x2, y2, z2);

            y2 += BR_WIDTH_1;

            SETPOINT(2, 1, x2, y2, z + BR_HEIGHT_2);
            SETPOINT(2, 0, x2, y2, z2);

            x2 -= BR_WIDTH_0;

            SETPOINT(3, 1, x2, y2, z + BR_HEIGHT_2);
            SETPOINT(3, 0, x2, y2, z2);

            y2 -= BR_WIDTH_1;

            SETPOINT(4, 1, x2, y2, z + BR_HEIGHT_2);
            SETPOINT(4, 0, x2, y2, z2);

            CHECKDISPLIST2("pylon2", 4, "S2Bg", 0);

            SETPOINT(0, 1, x, y, z + BR_HEIGHT_1);
            SETPOINT(0, 0, x, y, z + BR_HEIGHT_2);

            y -= BR_WIDTH_1;

            SETPOINT(1, 1, x, y, z + BR_HEIGHT_1);
            SETPOINT(1, 0, x, y, z + BR_HEIGHT_2);

            x += BR_WIDTH_0;

            SETPOINT(2, 1, x, y, z + BR_HEIGHT_1);
            SETPOINT(2, 0, x, y, z + BR_HEIGHT_2);

            y += BR_WIDTH_1;

            SETPOINT(3, 1, x, y, z + BR_HEIGHT_1);
            SETPOINT(3, 0, x, y, z + BR_HEIGHT_2);

            x -= BR_WIDTH_0;

            SETPOINT(3, 1, x + BR_WIDTH_0, y, z + BR_HEIGHT_1);
            SETPOINT(3, 0, x, y, z + BR_HEIGHT_1);

            y -= BR_WIDTH_1;

            SETPOINT(4, 1, x + BR_WIDTH_0, y, z + BR_HEIGHT_1);
            SETPOINT(4, 0, x, y, z + BR_HEIGHT_1);

            y += BR_WIDTH_1; /* back to origin */

            NEWDISPLIST(false, "S3Bg", 0);

            y2 += BR_WIDTH_1;

            SETPOINT(0, 1, x2 + BR_WIDTH_0, y2, z + BR_HEIGHT_1);
            SETPOINT(0, 0, x2, y2, z + BR_HEIGHT_1);

            y2 -= BR_WIDTH_1;

            SETPOINT(1, 1, x2 + BR_WIDTH_0, y2, z + BR_HEIGHT_1);
            SETPOINT(1, 0, x2, y2, z + BR_HEIGHT_1);

            x2 += BR_WIDTH_0;

            SETPOINT(1, 1, x2, y2, z + BR_HEIGHT_1);
            SETPOINT(1, 0, x2, y2, z + BR_HEIGHT_2);

            y2 += BR_WIDTH_1;

            SETPOINT(2, 1, x2, y2, z + BR_HEIGHT_1);
            SETPOINT(2, 0, x2, y2, z + BR_HEIGHT_2);

            x2 -= BR_WIDTH_0;

            SETPOINT(3, 1, x2, y2, z + BR_HEIGHT_1);
            SETPOINT(3, 0, x2, y2, z + BR_HEIGHT_2);

            y2 -= BR_WIDTH_1;

            SETPOINT(4, 1, x2, y2, z + BR_HEIGHT_1);
            SETPOINT(4, 0, x2, y2, z + BR_HEIGHT_2);

            /* Middle on the bridge */
            CHECKDISPLIST2("pylon3", 4, "S4Bg", 2);

            SETPOINT(0, 0, x2, y2, z + BR_HEIGHT_2);
            SETPOINT(1, 0, x, y, z + BR_HEIGHT_2);
            SETPOINT(0, 0.25, x2, y2, z + BR_HEIGHT_1);
            SETPOINT(1, 0.25, x, y, z + BR_HEIGHT_1);

            x += BR_WIDTH_0;
            x2 += BR_WIDTH_0;

            SETPOINT(0, 0.5, x2, y2, z + BR_HEIGHT_1);
            SETPOINT(1, 0.5, x, y, z + BR_HEIGHT_1);

            SETPOINT(0, 0.75, x2, y2, z + BR_HEIGHT_2);
            SETPOINT(1, 0.75, x, y, z + BR_HEIGHT_2);

            x -= BR_WIDTH_0;
            x2 -= BR_WIDTH_0;

            SETPOINT(0, 1, x2, y2, z + BR_HEIGHT_2);
            SETPOINT(1, 1, x, y, z + BR_HEIGHT_2);
        }

        /* draw the pits (initPits was called before the barriers) */
        curSurfType = Ac3d::Surface::PolygonDoubleSidedSmooth; // this must be 2 sided

        switch (pits->type)
        {
        case TR_PIT_ON_TRACK_SIDE: {
            static int uid = 1;
            t3Dd normvec;

            startNeeded = true;
            sprintf(sname, "P%dts", uid++);
            CHECKDISPLIST3("concrete2.png", 4, sname, pits->driversPits[0].pos.seg->id);

            RtTrackLocal2Global(&(pits->driversPits[0].pos), &x, &y, pits->driversPits[0].pos.type);
            RtTrackSideNormalG(pits->driversPits[0].pos.seg, x, y, pits->side, &normvec);
            z2 = RtTrackHeightG(pits->driversPits[0].pos.seg, x, y);

            x2 = x + PIT_TOP * normvec.x;
            y2 = y + PIT_TOP * normvec.y;
            SETPOINT(1.0 - PIT_TOP, PIT_HEIGHT - PIT_TOP, x2, y2, z2 + PIT_HEIGHT - PIT_TOP);
            SETPOINT(1.0 - PIT_TOP, PIT_HEIGHT, x2, y2, z2 + PIT_HEIGHT);

            x2 = x;
            y2 = y;
            SETPOINT(1.0, PIT_HEIGHT - PIT_TOP, x2, y2, z2 + PIT_HEIGHT - PIT_TOP);

            x2 = x - PIT_DEEP * normvec.x;
            y2 = y - PIT_DEEP * normvec.y;
            SETPOINT(1.0 + PIT_DEEP, PIT_HEIGHT, x2, y2, z2 + PIT_HEIGHT);

            x2 = x;
            y2 = y;
            SETPOINT(1.0, 0, x2, y2, z2);

            x2 = x - PIT_DEEP * normvec.x;
            y2 = y - PIT_DEEP * normvec.y;
            SETPOINT(1.0 + PIT_DEEP, 0, x2, y2, z2);

            for (i = 0; i < pits->driversPitsNb; i++)
            {
                startNeeded = true;
                sprintf(sname, "P%dts", uid++);
                CHECKDISPLIST3("concrete.png", 4, sname, pits->driversPits[i].pos.seg->id);

                RtTrackLocal2Global(&(pits->driversPits[i].pos), &x, &y, pits->driversPits[i].pos.type);
                RtTrackSideNormalG(pits->driversPits[i].pos.seg, x, y, pits->side, &normvec);
                x2 = x;
                y2 = y;
                z2 = RtTrackHeightG(pits->driversPits[i].pos.seg, x2, y2);

                if (pits->side == TR_RGT)
                {
                    x3 = x + pits->len * normvec.y;
                    y3 = y - pits->len * normvec.x;
                }
                else
                {
                    x3 = x - pits->len * normvec.y;
                    y3 = y + pits->len * normvec.x;
                }

                z3 = RtTrackHeightG(pits->driversPits[i].pos.seg, x3, y3);
                SETPOINT(pits->len, 0, x2, y2, z2 + PIT_HEIGHT - PIT_TOP);
                SETPOINT(0, 0, x3, y3, z3 + PIT_HEIGHT - PIT_TOP);

                tdble dx = PIT_TOP * normvec.x;
                tdble dy = PIT_TOP * normvec.y;
                SETPOINT(pits->len, PIT_TOP, x2 + dx, y2 + dy, z2 + PIT_HEIGHT - PIT_TOP);
                SETPOINT(0, PIT_TOP, x3 + dx, y3 + dy, z3 + PIT_HEIGHT - PIT_TOP);
                SETPOINT(pits->len, 2 * PIT_TOP, x2 + dx, y2 + dy, z2 + PIT_HEIGHT);
                SETPOINT(0, 2 * PIT_TOP, x3 + dx, y3 + dy, z3 + PIT_HEIGHT);

                dx = -PIT_DEEP * normvec.x;
                dy = -PIT_DEEP * normvec.y;

                SETPOINT(pits->len, 2 * PIT_TOP + PIT_DEEP, x2 + dx, y2 + dy, z2 + PIT_HEIGHT);
                SETPOINT(0, 2 * PIT_TOP + PIT_DEEP, x3 + dx, y3 + dy, z3 + PIT_HEIGHT);
                SETPOINT(pits->len, 2 * PIT_TOP + PIT_DEEP + PIT_HEIGHT, x2 + dx, y2 + dy, z2);
                SETPOINT(0, 2 * PIT_TOP + PIT_DEEP + PIT_HEIGHT, x3 + dx, y3 + dy, z3);
            } // for i

            startNeeded = true;
            i--;
            sprintf(sname, "P%dts", uid++);
            CHECKDISPLIST3("concrete2.png", 4, sname, pits->driversPits[i].pos.seg->id);

            RtTrackLocal2Global(&(pits->driversPits[i].pos), &x, &y, pits->driversPits[i].pos.type);
            RtTrackSideNormalG(pits->driversPits[i].pos.seg, x, y, pits->side, &normvec);

            if (pits->side == TR_RGT)
            {
                x += pits->len * normvec.y;
                y -= pits->len * normvec.x;
            }
            else
            {
                x -= pits->len * normvec.y;
                y += pits->len * normvec.x;
            }

            z2 = RtTrackHeightG(pits->driversPits[i].pos.seg, x, y);
            x2 = x + PIT_TOP * normvec.x;
            y2 = y + PIT_TOP * normvec.y;
            SETPOINT(1.0 - PIT_TOP, PIT_HEIGHT, x2, y2, z2 + PIT_HEIGHT);
            SETPOINT(1.0 - PIT_TOP, PIT_HEIGHT - PIT_TOP, x2, y2, z2 + PIT_HEIGHT - PIT_TOP);

            x2 = x - PIT_DEEP * normvec.x;
            y2 = y - PIT_DEEP * normvec.y;
            SETPOINT(1.0 + PIT_DEEP, PIT_HEIGHT, x2, y2, z2 + PIT_HEIGHT);

            x2 = x;
            y2 = y;
            SETPOINT(1.0, PIT_HEIGHT - PIT_TOP, x2, y2, z2 + PIT_HEIGHT - PIT_TOP);

            x2 = x - PIT_DEEP * normvec.x;
            y2 = y - PIT_DEEP * normvec.y;
            SETPOINT(1.0 + PIT_DEEP, 0, x2, y2, z2);

            x2 = x;
            y2 = y;
            SETPOINT(1.0, 0, x2, y2, z2);
            break; // TR_PIT_ON_TRACK_SIDE
        }
        case TR_PIT_NO_BUILDING:
            break;

        case TR_PIT_ON_SEPARATE_PATH:
            break;

        case TR_PIT_NONE:
            break;

        } // switch pits->type
    }
    CLOSEDISPLIST();
    printf("=== Indices really used = %d\n", nbvert);

    return 0;
} // InitScene

// True when two of the three strip vertices are at the same place, so the
// triangle has no area (e.g. the tip of a curb that tapers to zero width).
// Such triangles are skipped : they draw nothing and only spoil smooth normals.
static bool isDegenerate(int start, int a, int b, int c)
{
    const int idx[3] = { 3 * (start + a), 3 * (start + b), 3 * (start + c) };

    for (int m = 0; m < 3; m++)
    {
        const float *p = &trackvertices[idx[m]];
        const float *q = &trackvertices[idx[(m + 1) % 3]];

        if (sqr(p[0] - q[0]) + sqr(p[1] - q[1]) + sqr(p[2] - q[2]) < 1.0e-8f)
        {
            return true;
        }
    }

    return false;
}

static void saveObject(Ac3d &ac3d, int nb, int start, char *texture, char *name, Ac3d::Surface::SURF surfType)
{
    Ac3d::Object object;
    object.type = "poly";
    object.name = name;
    object.textures.emplace_back(texture);

    for (int i = 0; i < nb; i++)
    {
        int index = 3 * (start + i);
        object.vertices.emplace_back(trackvertices[index], trackvertices[index + 2], -trackvertices[index + 1]);
    }

    Ac3d::Surface   surface;
    surface.surf = surfType;
    surface.mat = 0;
    surface.refs.emplace_back(0, tracktexcoord[2 * start], tracktexcoord[2 * start + 1]);
    surface.refs.emplace_back(1, tracktexcoord[2 * (start + 1)], tracktexcoord[2 * (start + 1) + 1]);
    surface.refs.emplace_back(2, tracktexcoord[2 * (start + 2)], tracktexcoord[2 * (start + 2) + 1]);

    if (!isDegenerate(start, 0, 1, 2))
    {
        object.surfaces.push_back(surface);
    }

    /* triangle strip conversion to triangles */
    for (int i = 2; i < nb - 1; i++)
    {
        if (isDegenerate(start, i - 1, i, i + 1))
        {
            continue;
        }

        surface.surf = surfType;
        surface.mat = 0;
        surface.refs.clear();

        if ((i % 2) == 0)
        {
            int index = i;
            surface.refs.emplace_back(index, tracktexcoord[2 * (start + index)], tracktexcoord[2 * (start + index) + 1]);
            index = i - 1;
            surface.refs.emplace_back(index, tracktexcoord[2 * (start + index)], tracktexcoord[2 * (start + index) + 1]);
            index = i + 1;
            surface.refs.emplace_back(index, tracktexcoord[2 * (start + index)], tracktexcoord[2 * (start + index) + 1]);
        }
        else
        {
            int index = i - 1;
            surface.refs.emplace_back(index, tracktexcoord[2 * (start + index)], tracktexcoord[2 * (start + index) + 1]);
            index = i;
            surface.refs.emplace_back(index, tracktexcoord[2 * (start + index)], tracktexcoord[2 * (start + index) + 1]);
            index = i + 1;
            surface.refs.emplace_back(index, tracktexcoord[2 * (start + index)], tracktexcoord[2 * (start + index) + 1]);
        }

        object.surfaces.push_back(surface);
    }

    // a skipped triangle can leave a vertex nothing uses (the tip of a tapered
    // curb): keep only the vertices the surfaces use, and no object at all when
    // every triangle was skipped
    if (object.surfaces.empty())
        return;

    std::vector<int> newIndex(object.vertices.size(), -1);
    std::vector<Ac3d::V3d> used;

    for (auto &usedSurface : object.surfaces)
    {
        for (auto &ref : usedSurface.refs)
        {
            if (newIndex[ref.index] == -1)
            {
                newIndex[ref.index] = static_cast<int>(used.size());
                used.push_back(object.vertices[ref.index]);
            }
            ref.index = newIndex[ref.index];
        }
    }
    object.vertices = used;

    ac3d.addObject(object);
    ac3d.stack.pop();
}

static void SaveMainTrack(Ac3d &ac3d, bool bump, bool raceline)
{
    tDispElt *aDispElt;
    char buf[256];
    int i;

    for (i = 0; i < GroupNb; i++)
    {
        if (Groups[i].nb != 0)
        {
            aDispElt = Groups[i].dispList;
            sprintf(buf, "TKMN%d", i);

            Ac3d::Object object;
            object.type = "group";
            object.name = buf;
            ac3d.addObject(object);

            do
            {
                aDispElt = aDispElt->next;
                if (aDispElt->nb != 0)
                {
                    sprintf(buf, "%s%d", aDispElt->name, aDispElt->id);

                    // skip bad display lists
                    if (aDispElt->nb > 0 && aDispElt->nb < 3)
                    {
                        GfLogWarning("Bug: Display list %s has %d vertices!\n", buf, aDispElt->nb);
                        continue;
                    }

                    if (bump)
                    {
                        saveObject(ac3d, aDispElt->nb, aDispElt->start, aDispElt->texture->namebump, buf, aDispElt->surfType);
                    }
                    else if (raceline)
                    {
                        saveObject(ac3d, aDispElt->nb, aDispElt->start, aDispElt->texture->nameraceline, buf, aDispElt->surfType);
                    }
                    else
                    {
                        saveObject(ac3d, aDispElt->nb, aDispElt->start, aDispElt->texture->name, buf, aDispElt->surfType);
                    }
                }
            } while (aDispElt != Groups[i].dispList);

            ac3d.stack.pop();
        }
    }
}

/** Calculate track parameters and exit without any file creation
    It is for information only, mainly for use from TrackEditor.
    @param	Track	track structure
    @param	TrackHandle	handle on the track description
    @return	none
*/
void CalculateTrack(tTrack *Track, void *TrackHandle, bool bump, bool raceline, bool bridge)
{
    TrackStep = GfParmGetNum(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_TSTEP, nullptr, TrackStep);
    printf("Track step: %.2f ", TrackStep);

    InitScene(Track, TrackHandle, bump, raceline, bridge);

    printf("Calculation finished\n");
}

/** Generate the track AC3D file(s).
    @param	Track	track structure
    @param	TrackHandle	handle on the track description
    @param	outFile	output file name for track only
    @param	AllFd	fd of the merged file
    @return	none
*/
void GenerateTrack(tTrack *Track, void *TrackHandle, const std::string &outFile, Ac3d &allAc3d, bool all, bool bump, bool raceline, bool bridge)
{
    TrackStep = GfParmGetNum(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_TSTEP, nullptr, TrackStep);
    printf("Track step: %.2f ", TrackStep);

    InitScene(Track, TrackHandle, bump, raceline, bridge);

    if (!outFile.empty())
    {
        Ac3d    ac3d;
        ac3d.addDefaultMaterial();
        Ac3d::Object object;
        object.type = "group";
        object.name = "track";
        ac3d.addObject(object);
        SaveMainTrack(ac3d, bump, raceline);
        ac3d.writeFile(outFile, false);
    }

    if (all)
    {
        Ac3d::Object object;
        object.type = "group";
        object.name = "track";
        allAc3d.addObject(object);
        SaveMainTrack(allAc3d, bump, raceline);
        allAc3d.stack.pop();
    }
}
