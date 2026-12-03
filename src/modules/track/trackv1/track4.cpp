/***************************************************************************

    file                 : track4.cpp
    created              : Sat May 18 12:46:26 CEST 2002
    copyright            : (C) 2002 by Eric Espie
    email                : eric.espie@torcs.org
    version              : $Id: track4.cpp 9020 2023-06-20 00:38:24Z iobyte $

 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <portability.h>
#include <robottools.h>
#include <tgf.h>
#include <track.h>

#include "trackinc.h"

static tdble xmin, xmax, ymin, ymax, zmin, zmax;

/*
 * Sides global variables
 */
static const char *SectSide[2] = {TRK_SECT_RSIDE, TRK_SECT_LSIDE};
static const char *SectBorder[2] = {TRK_SECT_RBORDER, TRK_SECT_LBORDER};
static const char *SectBarrier[2] = {TRK_SECT_RBARRIER, TRK_SECT_LBARRIER};

static const char *ValStyle[] = {
#define X(x) TRK_VAL_##x,
    TRACK_SEG_STYLES
#undef X
};

static tdble         sideEndWidth[2];
static tdble         sideStartWidth[2];
// a side's width along its segment (experimental, see TRK_ATT_EDGEMODE): whether
// it's a spline, its slopes at the segment's start and end (m of width per m
// along), and the segment's length, for the spline's tangents
static bool          sideSpline[2];
static tdble         sideStartTangent[2];
static tdble         sideEndTangent[2];
static tdble         sideSegLength[2];
// how high a side's outer edge is raised above its inner edge and its tilt at the
// segment's start and end (experimental: the side's "start height" and "end
// height", or "height"), m, and whether the segment's side has them
static tdble         sideStartHeight[2];
static tdble         sideEndHeight[2];
static bool          sideHasHeights[2];
// the side steps with heights of their own, for WeldSideCorners
static std::vector<tTrackSeg *> raisedSides;
static int           sideBankType[2];
static const char    *sideMaterial[2];
static tTrackSurface *sideSurface[2];

static int envIndex;
static tdble DoVfactor = 1.0;

static tdble borderStartWidth[2];
static tdble borderEndWidth[2];
static tdble borderHeight[2];
static tdble borderStartHeight[2];
static tdble borderEndHeight[2];
static tSegStyle borderStyle[2];
static const char *borderMaterial[2];
static tTrackSurface *borderSurface[2];

static tdble barrierWidth[2];
static tdble barrierHeight[2];
static tSegStyle barrierStyle[2];
static const char *barrierMaterial[2];
static tTrackSurface *barrierSurface[2];

// a curb inside a plan border, at its inner edge (experimental, see
// TRK_ATT_CURBSWIDTH): its widths and heights at the segment's start and end as
// the segment sets them or carries them on, its surface's name, and the surface,
// added to the track only once a curb uses it
static tdble curbStartWidth[2];
static tdble curbEndWidth[2];
static tdble curbStartHeight[2];
static tdble curbEndHeight[2];
static const char *curbMaterial[2];
static tTrackSurface *curbSurface[2];

// Pits variables
static tTrackSeg *pitEntrySeg = NULL;
static tTrackSeg *pitExitSeg = NULL;
static tTrackSeg *pitStart = NULL;
static tTrackSeg *pitBuildingsStart = NULL;
static tTrackSeg *pitBuildingsEnd = NULL;
static tTrackSeg *pitEnd = NULL;

static tTrackPitInfo *pits = NULL;

static tdble GlobalStepLen = 0;
static const int BUFSIZE = 1024;
static char path[BUFSIZE];
static char path2[BUFSIZE];

inline void TSTX(tdble x)
{
    xmin = MIN(xmin, x);
    xmax = MAX(xmax, x);
}
inline void TSTY(tdble y)
{
    ymin = MIN(ymin, y);
    ymax = MAX(ymax, y);
}
inline void TSTZ(tdble z)
{
    zmin = MIN(zmin, z);
    zmax = MAX(zmax, z);
}

/*
 * Variable track width: the height of the center line between edges at left and
 * right, when the center line is leftHalf from the left edge and rightHalf from
 * the right one. Halfway when they're the same, so a track of one width builds as
 * it always has.
 */
static tdble CenterHeight(tdble left, tdble right, tdble leftHalf, tdble rightHalf)
{
    tdble w = leftHalf + rightHalf;

    if (!(w > 0) || leftHalf == rightHalf)
        return (tdble)((left + right) / 2.0);

    return right + (left - right) * rightHalf / w;
}

/*
 * How far the inner edge of a border or side outside curSeg drifts along it, per
 * unit of toStart, positive away from the main track (tTrackSeg::Kyi): the main
 * track's right edge by -Kyi (Kyi is how far it moves left), its left edge and a
 * border's or side's outer edge by Kyl + Kyi. 0 when no width changes.
 */
static tdble InnerDrift(const tTrackSeg *curSeg, int side)
{
    if (curSeg->type2 == TR_MAIN && side == TR_SIDE_RGT)
        return 0 - curSeg->Kyi;

    return curSeg->Kyl + curSeg->Kyi;
}

static tTrackSurface *AddTrackSurface(void *TrackHandle, tTrack *theTrack, const char *material)
{
    tTrackSurface *curSurf;

    /* search within existing surfaces */
    curSurf = theTrack->surfaces;

    while (curSurf)
    {
        if (strcmp(curSurf->material, material) == 0)
        {
            return curSurf;
        }

        curSurf = curSurf->next;
    }

    /* Create a new surface */
    curSurf = (tTrackSurface *)malloc(sizeof(tTrackSurface));

    if (!curSurf)
    {
        GfFatal("AddTrackSurface: Memory allocation failed\n");
    }

    curSurf->material = material;
    snprintf(path, sizeof(path), "%s/%s", TRK_SECT_SURFACES, material);
    curSurf->kFriction = curSurf->kFrictionDry = GfParmGetNum(TrackHandle, path, TRK_ATT_FRICTION, (char *)NULL, 0.8f);
    curSurf->kRollRes = GfParmGetNum(TrackHandle, path, TRK_ATT_ROLLRES, (char *)NULL, 0.001f);
    curSurf->kRoughness = GfParmGetNum(TrackHandle, path, TRK_ATT_ROUGHT, (char *)NULL, 0.0f) / 2.0f;
    curSurf->kRoughWaveLen = (tdble)(2.0 * PI / GfParmGetNum(TrackHandle, path, TRK_ATT_ROUGHTWL, (char *)NULL, 1.0f));
    curSurf->kDammage = GfParmGetNum(TrackHandle, path, TRK_ATT_DAMMAGE, (char *)NULL, 10.0f);
    curSurf->kRebound = GfParmGetNum(TrackHandle, path, TRK_ATT_REBOUND, (char *)NULL, 0.5f);

    // GfLogDebug("                      %.4f | %s\n",
    //		   curSurf->kFrictionDry, curSurf->material);

    curSurf->next = theTrack->surfaces;
    theTrack->surfaces = curSurf;

    return curSurf;
}

static void InitSides(void *TrackHandle, tTrack *theTrack)
{
    const char *style;
    static char path[BUFSIZE];

    for (int side = 0; side < 2; side++)
    {
        /* Sides */
        snprintf(path, sizeof(path), "%s/%s", TRK_SECT_MAIN, SectSide[side]);
        sideMaterial[side] = GfParmGetStr(TrackHandle, path, TRK_ATT_SURF, TRK_VAL_GRASS);
        sideSurface[side] = AddTrackSurface(TrackHandle, theTrack, sideMaterial[side]);
        sideEndWidth[side] = GfParmGetNum(TrackHandle, path, TRK_ATT_WIDTH, (char *)NULL, 0.0);

        /* banking of sides */
        if (strcmp(TRK_VAL_LEVEL, GfParmGetStr(TrackHandle, path, TRK_ATT_BANKTYPE, TRK_VAL_LEVEL)) == 0)
        {
            sideBankType[side] = 0;
        }
        else
        {
            sideBankType[side] = 1;
        }

        /* Borders */
        snprintf(path, sizeof(path), "%s/%s", TRK_SECT_MAIN, SectBorder[side]);
        borderMaterial[side] = GfParmGetStr(TrackHandle, path, TRK_ATT_SURF, TRK_VAL_GRASS);
        borderSurface[side] = AddTrackSurface(TrackHandle, theTrack, borderMaterial[side]);
        borderStartWidth[side] = borderEndWidth[side] =
            GfParmGetNum(TrackHandle, path, TRK_ATT_WIDTH, (char *)NULL, 0.0);
        borderHeight[side] = GfParmGetNum(TrackHandle, path, TRK_ATT_HEIGHT, (char *)NULL, 0.0);
        style = GfParmGetStr(TrackHandle, path, TRK_ATT_STYLE, TRK_VAL_PLAN);

        if (strcmp(style, TRK_VAL_PLAN) == 0)
        {
            borderStyle[side] = TR_PLAN;
            borderHeight[side] = 0;
        }
        else if (strcmp(style, TRK_VAL_CURB) == 0)
        {
            borderStyle[side] = TR_CURB;
        }
        else
        {
            borderStyle[side] = TR_WALL;
        }
        borderStartHeight[side] = borderEndHeight[side] = borderHeight[side];
        // no curb inside a plan border until a segment sets one (the Main Track has
        // none): 5 cm high, in the curb surface of its side, as the track editor has it
        curbStartWidth[side] = curbEndWidth[side] = 0;
        curbStartHeight[side] = curbEndHeight[side] = 0.05f;
        curbMaterial[side] = side == TR_SIDE_RGT ? "curb-5cm-r" : "curb-5cm-l";
        curbSurface[side] = NULL;
        // the side's width is linear and level before the first segment
        sideSpline[side] = false;
        sideStartTangent[side] = sideEndTangent[side] = 0;
        sideSegLength[side] = 0;
        sideHasHeights[side] = false;
        sideStartHeight[side] = sideEndHeight[side] = 0;

        /* Barrier parameters */
        snprintf(path, sizeof(path), "%s/%s", TRK_SECT_MAIN, SectBarrier[side]);
        barrierMaterial[side] = GfParmGetStr(TrackHandle, path, TRK_ATT_SURF, TRK_VAL_BARRIER);
        barrierSurface[side] = AddTrackSurface(TrackHandle, theTrack, barrierMaterial[side]);
        barrierHeight[side] = GfParmGetNum(TrackHandle, path, TRK_ATT_HEIGHT, (char *)NULL, 0.6f);
        style = GfParmGetStr(TrackHandle, path, TRK_ATT_STYLE, TRK_VAL_FENCE);

        if (strcmp(style, TRK_VAL_FENCE) == 0)
        {
            barrierStyle[side] = TR_FENCE;
            barrierWidth[side] = 0;
        }
        else if (strcmp(style, TRK_VAL_FENCE1) == 0)
        {
            barrierStyle[side] = TR_FENCE1;
            barrierWidth[side] = 0;
        }
        else if (strcmp(style, TRK_VAL_FENCE2) == 0)
        {
            barrierStyle[side] = TR_FENCE2;
            barrierWidth[side] = 0;
        }
        else if (strcmp(style, TRK_VAL_INVISIBLE) == 0)
        {
            // experimental: not drawn, but the cars hit it
            barrierStyle[side] = TR_INVISIBLE;
            barrierWidth[side] = 0;
            barrierHeight[side] = 0;
        }
        else
        {
            barrierStyle[side] = TR_WALL;
            barrierWidth[side] = GfParmGetNum(TrackHandle, path, TRK_ATT_WIDTH, (char *)NULL, 0.5);
        }
    }
}

/*
 * A spline side's width (TRK_ATT_EDGEMODE) a fraction t of the way along its
 * segment: the Hermite curve from its start width to its end width with its slopes
 * there, as the profile's heights are (and as the track editor has it).
 */
static tdble SideSplineWidth(int side, double t)
{
    const double t2 = t * t, t3 = t * t2;
    const double h1 = 3 * t2 - 2 * t3, h0 = 1 - h1, h2 = t3 - 2 * t2 + t, h3 = t3 - t2;

    return (tdble)(h0 * sideStartWidth[side] + h1 * sideEndWidth[side] +
                   h2 * sideStartTangent[side] * sideSegLength[side] + h3 * sideEndTangent[side] * sideSegLength[side]);
}

/* A side step's tilt across and slopes along, from its corners' heights. */
static void SideSlopes(tTrackSeg *s)
{
    if (s->startWidth > 0)
        s->angle[TR_XS] = atan2(s->vertex[TR_SL].z - s->vertex[TR_SR].z, s->startWidth);
    if (s->endWidth > 0)
        s->angle[TR_XE] = atan2(s->vertex[TR_EL].z - s->vertex[TR_ER].z, s->endWidth);
    const tdble along = s->type == TR_STR ? s->length : s->arc;
    if (along == 0)
        return;
    if (s->type == TR_STR)
    {
        s->angle[TR_YR] = atan2(s->vertex[TR_ER].z - s->vertex[TR_SR].z, s->length);
        s->angle[TR_YL] = atan2(s->vertex[TR_EL].z - s->vertex[TR_SL].z, s->length);
    }
    else
    {
        s->angle[TR_YR] = atan2(s->vertex[TR_ER].z - s->vertex[TR_SR].z, s->arc * s->radiusr);
        s->angle[TR_YL] = atan2(s->vertex[TR_EL].z - s->vertex[TR_SL].z, s->arc * s->radiusl);
    }
    s->Kzl = (s->vertex[TR_ER].z - s->vertex[TR_SR].z) / along;
    s->Kzw = (s->angle[TR_XE] - s->angle[TR_XS]) / along;
}

/*
 * The main segment m's side step on a hand (TR_SIDE_RGT or TR_SIDE_LFT), past its
 * border if it has one, or NULL when it has none.
 */
static tTrackSeg *SideOf(tTrackSeg *m, int side)
{
    tTrackSeg *e = m->side[side];

    if (e && (e->type2 == TR_RBORDER || e->type2 == TR_LBORDER))
        e = e->side[side];
    return e && (e->type2 == TR_RSIDE || e->type2 == TR_LSIDE) ? e : NULL;
}

static bool IsRaised(const tTrackSeg *s)
{
    for (const tTrackSeg *r : raisedSides)
        if (r == s)
            return true;
    return false;
}

/*
 * Where one side step's outer corner is where the next one's starts but only one
 * of them has side heights, the other's corner is moved to its height, so the side
 * has no crack across it there (as the track editor does).
 */
static void WeldSideCorners(tTrack *theTrack)
{
    if (raisedSides.empty() || !theTrack->seg)
        return;
    tTrackSeg *first = theTrack->seg->next, *m = first;
    do
    {
        for (int side = 0; side < 2; side++)
        {
            tTrackSeg *a = SideOf(m, side), *b = SideOf(m->next, side);
            if (!a || !b || a == b)
                continue;
            const int start = side == TR_SIDE_RGT ? TR_SR : TR_SL, end = side == TR_SIDE_RGT ? TR_ER : TR_EL;
            t3Dd &pa = a->vertex[end], &pb = b->vertex[start];
            if (fabs(pa.x - pb.x) > 0.001 || fabs(pa.y - pb.y) > 0.001 || pa.z == pb.z)
                continue;
            const bool ra = IsRaised(a), rb = IsRaised(b);
            if (ra == rb)
                continue;
            if (ra)
            {
                pb.z = pa.z;
                SideSlopes(b);
            }
            else
            {
                pa.z = pb.z;
                SideSlopes(a);
            }
        }
        m = m->next;
    } while (m != first);
}

static void AddSides(tTrackSeg *curSeg, void *TrackHandle, tTrack *theTrack, int curStep, int steps, tdble segLength)
{
    tTrackSeg *curSide;
    tTrackSeg *mSeg;
    tTrackSeg *curBorder;
    tTrackBarrier *curBarrier;
    tdble x, y, z;
    tdble al, alfl;
    tdble x1, x2, y1, y2;
    tdble sw, ew, bsw, bew, bmax, bsh, beh;
    tdble minWidth;
    tdble maxWidth;
    tdble borderDrift, sideDrift;
    int type;
    const char *style;
    tdble Kew, Kbw, Kbh;
    static char path[BUFSIZE];
    static char path2[BUFSIZE << 1];
    char *segName;

    x = y = z = 0;
    mSeg = curSeg;

    snprintf(path, sizeof(path), "%s/%s", TRK_SECT_MAIN, TRK_LST_SEGMENTS);
    segName = GfParmListGetCurEltName(TrackHandle, path);
    snprintf(path, sizeof(path), "%s/%s/%s", TRK_SECT_MAIN, TRK_LST_SEGMENTS, segName);

    for (int side = 0; side < 2; side++)
    {
        curSeg = mSeg;

        if (curStep == 0)
        {
            /* Side parameters */
            snprintf(path2, sizeof(path2), "%s/%s", path, SectSide[side]);

            // use TRK_ATT_WIDTH if it exists
            if (GfParmExistsParam(TrackHandle, path2, TRK_ATT_WIDTH))
            {
                sw = ew = GfParmGetNum(TrackHandle, path2, TRK_ATT_WIDTH, (char *)NULL, 0.0);
            }
            else
            {
                sw = GfParmGetNum(TrackHandle, path2, TRK_ATT_SWIDTH, (char *)NULL, sideEndWidth[side]);
                ew = GfParmGetNum(TrackHandle, path2, TRK_ATT_EWIDTH, (char *)NULL, sw);
            }

            sideStartWidth[side] = sw;
            sideEndWidth[side] = ew;
            sideMaterial[side] = GfParmGetStr(TrackHandle, path2, TRK_ATT_SURF, sideMaterial[side]);
            sideSurface[side] = AddTrackSurface(TrackHandle, theTrack, sideMaterial[side]);

            // How its width goes along the segment: linear, or a spline its slopes at
            // the start and end set. A spline's slope that isn't set is the side
            // before's end slope; a linear side's are its straight line's.
            const tdble before = sideEndTangent[side];
            sideSegLength[side] = segLength;
            sideSpline[side] = strcmp(GfParmGetStr(TrackHandle, path2, TRK_ATT_EDGEMODE, TRK_VAL_LINEAR), TRK_VAL_SPLINE) == 0;
            if (sideSpline[side])
            {
                sideStartTangent[side] = GfParmGetNum(TrackHandle, path2, TRK_ATT_STGT, (char *)NULL, before);
                sideEndTangent[side] = GfParmGetNum(TrackHandle, path2, TRK_ATT_ETGT, (char *)NULL, before);
            }
            else
                sideStartTangent[side] = sideEndTangent[side] = segLength > 0 ? (ew - sw) / segLength : 0;

            // How high its outer edge is raised: "height" sets both ends, else "start
            // height" and "end height", one not set being 0. Not carried on to the next
            // segment, as a side's heights aren't.
            if (GfParmExistsParam(TrackHandle, path2, TRK_ATT_HEIGHT))
            {
                sideHasHeights[side] = true;
                sideStartHeight[side] = sideEndHeight[side] = GfParmGetNum(TrackHandle, path2, TRK_ATT_HEIGHT, (char *)NULL, 0);
            }
            else
            {
                sideHasHeights[side] = GfParmExistsParam(TrackHandle, path2, TRK_ATT_SHEIGHT) || GfParmExistsParam(TrackHandle, path2, TRK_ATT_EHEIGHT);
                sideStartHeight[side] = GfParmGetNum(TrackHandle, path2, TRK_ATT_SHEIGHT, (char *)NULL, 0);
                sideEndHeight[side] = GfParmGetNum(TrackHandle, path2, TRK_ATT_EHEIGHT, (char *)NULL, 0);
            }

            /* Border parameters */
            snprintf(path2, sizeof(path2), "%s/%s", path, SectBorder[side]);
            // Same rules as sides: "width" sets both ends (old tracks unchanged);
            // otherwise "start width" defaults to the previous end width and
            // "end width" defaults to the start width.
            if (GfParmExistsParam(TrackHandle, path2, TRK_ATT_WIDTH))
            {
                bsw = bew = GfParmGetNum(TrackHandle, path2, TRK_ATT_WIDTH, (char *)NULL, 0.0);
            }
            else
            {
                bsw = GfParmGetNum(TrackHandle, path2, TRK_ATT_SWIDTH, (char *)NULL, borderEndWidth[side]);
                bew = GfParmGetNum(TrackHandle, path2, TRK_ATT_EWIDTH, (char *)NULL, bsw);
            }

            borderStartWidth[side] = bsw;
            borderEndWidth[side] = bew;
            // Heights the same way as widths: "height" sets both ends;
            // otherwise "start height" defaults to the previous end height and
            // "end height" defaults to the start height, but an end that is
            // not set and has no width is 0 high.
            const bool heightSet = GfParmExistsParam(TrackHandle, path2, TRK_ATT_HEIGHT);
            if (heightSet)
            {
                bsh = beh = GfParmGetNum(TrackHandle, path2, TRK_ATT_HEIGHT, (char *)NULL, 0.0);
            }
            else
            {
                // An end with no width has no height unless its height is set:
                // an end height that isn't set is the start height the segment
                // would otherwise have, not the 0 of a start with no width.
                const tdble inherited = GfParmGetNum(TrackHandle, path2, TRK_ATT_SHEIGHT, (char *)NULL, borderEndHeight[side]);
                const bool startSet = GfParmExistsParam(TrackHandle, path2, TRK_ATT_SHEIGHT);
                const bool endSet = GfParmExistsParam(TrackHandle, path2, TRK_ATT_EHEIGHT);
                bsh = (!startSet && bsw == 0) ? 0 : inherited;
                beh = endSet ? GfParmGetNum(TrackHandle, path2, TRK_ATT_EHEIGHT, (char *)NULL, inherited) : (bew == 0 ? 0 : inherited);
            }
            borderMaterial[side] = GfParmGetStr(TrackHandle, path2, TRK_ATT_SURF, borderMaterial[side]);
            borderSurface[side] = AddTrackSurface(TrackHandle, theTrack, borderMaterial[side]);
            style = GfParmGetStr(TrackHandle, path2, TRK_ATT_STYLE, ValStyle[borderStyle[side]]);

            if (strcmp(style, TRK_VAL_PLAN) == 0)
            {
                borderStyle[side] = TR_PLAN;
                bsh = beh = 0;
            }
            else if (strcmp(style, TRK_VAL_CURB) == 0)
            {
                borderStyle[side] = TR_CURB;
            }
            else
            {
                borderStyle[side] = TR_WALL;
            }

            // A curb whose segment sets "height" and whose widths differ keeps
            // the slope of the segment's wide end: its height goes with its
            // width, from that height at the wide end down in proportion (to
            // nothing where it narrows to zero). Worked out for the whole
            // segment, so each step keeps that slope, and the next segment
            // starts as high as this one ends. Start and end heights, and a
            // height carried on from the previous segment, are used as they
            // are: equal ones give a curb of one height whatever its width.
            if (heightSet && borderStyle[side] == TR_CURB && fabs(bsw - bew) >= 0.001f)
            {
                const tdble wide = MAX(bsw, bew);
                const tdble h = bsh;
                bsh = h * bsw / wide;
                beh = h * bew / wide;
            }

            borderStartHeight[side] = bsh;
            borderEndHeight[side] = beh;
            borderHeight[side] = MAX(bsh, beh);

            // A curb inside a plan border (experimental), the way the border's start
            // and end values go: a start not set is the previous segment's end, an end
            // not set is the start. Carried on whatever the border's style; it's
            // built only on a plan border.
            curbStartWidth[side] = GfParmGetNum(TrackHandle, path2, TRK_ATT_CURBSWIDTH, (char *)NULL, curbEndWidth[side]);
            curbEndWidth[side] = GfParmGetNum(TrackHandle, path2, TRK_ATT_CURBEWIDTH, (char *)NULL, curbStartWidth[side]);
            curbStartHeight[side] = GfParmGetNum(TrackHandle, path2, TRK_ATT_CURBSHEIGHT, (char *)NULL, curbEndHeight[side]);
            curbEndHeight[side] = GfParmGetNum(TrackHandle, path2, TRK_ATT_CURBEHEIGHT, (char *)NULL, curbStartHeight[side]);
            {
                const char *material = GfParmGetStr(TrackHandle, path2, TRK_ATT_CURBSURF, curbMaterial[side]);
                if (strcmp(material, curbMaterial[side]) != 0)
                {
                    curbMaterial[side] = material;
                    curbSurface[side] = NULL;
                }
            }

            /* Barrier parameters */
            snprintf(path2, sizeof(path2), "%s/%s", path, SectBarrier[side]);
            barrierMaterial[side] = GfParmGetStr(TrackHandle, path2, TRK_ATT_SURF, barrierMaterial[side]);
            barrierSurface[side] = AddTrackSurface(TrackHandle, theTrack, barrierMaterial[side]);
            barrierHeight[side] = GfParmGetNum(TrackHandle, path2, TRK_ATT_HEIGHT, (char *)NULL, barrierHeight[side]);
            style = GfParmGetStr(TrackHandle, path2, TRK_ATT_STYLE, ValStyle[barrierStyle[side]]);

            if (strcmp(style, TRK_VAL_FENCE) == 0)
            {
                barrierStyle[side] = TR_FENCE;
                barrierWidth[side] = 0;
            }
            else if (strcmp(style, TRK_VAL_FENCE1) == 0)
            {
                barrierStyle[side] = TR_FENCE1;
                barrierWidth[side] = 0;
            }
            else if (strcmp(style, TRK_VAL_FENCE2) == 0)
            {
                barrierStyle[side] = TR_FENCE2;
                barrierWidth[side] = 0;
            }
            else if (strcmp(style, TRK_VAL_WALL) == 0)
            {
                barrierStyle[side] = TR_WALL;
                barrierWidth[side] = GfParmGetNum(TrackHandle, path2, TRK_ATT_WIDTH, (char *)NULL, barrierWidth[side]);
            }
            else if (strcmp(style, TRK_VAL_NO_BARRIER) == 0)
            {
                barrierStyle[side] = TR_NO_BARRIER;
                barrierWidth[side] = 0;
                barrierHeight[side] = 0;
            }
            else if (strcmp(style, TRK_VAL_INVISIBLE) == 0)
            {
                // experimental: not drawn, but the cars hit it
                barrierStyle[side] = TR_INVISIBLE;
                barrierWidth[side] = 0;
                barrierHeight[side] = 0;
            }
        }
        else
        {
            sw = sideStartWidth[side];
            ew = sideEndWidth[side];
            bsw = borderStartWidth[side];
            bew = borderEndWidth[side];
            bsh = borderStartHeight[side];
            beh = borderEndHeight[side];
        }

        Kew = (ew - sw) / (tdble)steps;
        ew = sw + (tdble)(curStep + 1) * Kew;
        sw = sw + (tdble)(curStep)*Kew;
        // a spline side's width is on its curve at the step's ends
        if (sideSpline[side] && sideSegLength[side] > 0)
        {
            sw = SideSplineWidth(side, (double)curStep / steps);
            ew = SideSplineWidth(side, (double)(curStep + 1) / steps);
        }

        Kbw = (bew - bsw) / (tdble)steps;
        bew = bsw + (tdble)(curStep + 1) * Kbw;
        bsw = bsw + (tdble)(curStep)*Kbw;

        Kbh = (beh - bsh) / (tdble)steps;
        beh = bsh + (tdble)(curStep + 1) * Kbh;
        bsh = bsh + (tdble)(curStep)*Kbh;

        /* Borders */
        if ((bsw != 0.0) || (bew != 0.0))
        {
            // its inner edge is the main track's edge, which drifts when the track's
            // width changes: the widest it gets includes that
            borderDrift = InnerDrift(curSeg, side);
            bmax = MAX(bsw, bew + borderDrift * (curSeg->type == TR_STR ? curSeg->length : curSeg->arc));
            curBorder = (tTrackSeg *)calloc(1, sizeof(tTrackSeg));
            curBorder->Kyi = borderDrift;

            if (side == 1)
            {
                curSeg->lside = curBorder;
                curBorder->vertex[TR_SR] = curSeg->vertex[TR_SL];
                curBorder->vertex[TR_ER] = curSeg->vertex[TR_EL];
                curBorder->type2 = TR_LBORDER;
				curBorder->rside = curSeg;
            }
            else
            {
                curSeg->rside = curBorder;
                curBorder->vertex[TR_SL] = curSeg->vertex[TR_SR];
                curBorder->vertex[TR_EL] = curSeg->vertex[TR_ER];
                curBorder->type2 = TR_RBORDER;
				curBorder->lside = curSeg;
            }

            type = sideBankType[side];
            curBorder->name = curSeg->name;
            curBorder->id = curSeg->id;
            curBorder->startWidth = bsw;
            curBorder->endWidth = bew;
            curBorder->width = MIN(bsw, bew);
            curBorder->type = curSeg->type;
            curBorder->surface = borderSurface[side];
            // height is the highest, for what uses one height; the height
            // along it is RtTrackGetBorderHeight()
            curBorder->startHeight = bsh;
            curBorder->endHeight = beh;
            curBorder->height = MAX(bsh, beh);
            curBorder->style = borderStyle[side];
            // a curb inside a plan border (experimental): no wider than the border at
            // the segment's ends, its widths and heights changing linearly along the
            // segment as the border's do
            if (borderStyle[side] == TR_PLAN)
            {
                const tdble cs = MAX(0.0f, MIN(curbStartWidth[side], borderStartWidth[side]));
                const tdble ce = MAX(0.0f, MIN(curbEndWidth[side], borderEndWidth[side]));
                if (cs > 0 || ce > 0)
                {
                    const tdble kw = (ce - cs) / (tdble)steps;
                    const tdble kh = (curbEndHeight[side] - curbStartHeight[side]) / (tdble)steps;
                    curBorder->curbStartWidth = cs + (tdble)curStep * kw;
                    curBorder->curbEndWidth = cs + (tdble)(curStep + 1) * kw;
                    curBorder->curbStartHeight = curbStartHeight[side] + (tdble)curStep * kh;
                    curBorder->curbEndHeight = curbStartHeight[side] + (tdble)(curStep + 1) * kh;
                    if (curbSurface[side] == NULL)
                        curbSurface[side] = AddTrackSurface(TrackHandle, theTrack, curbMaterial[side]);
                    curBorder->curbSurface = curbSurface[side];
                }
            }
            curBorder->envIndex = envIndex;
            curBorder->DoVfactor = DoVfactor;
            curBorder->angle[TR_XS] = curSeg->angle[TR_XS] * (tdble)type;
            curBorder->angle[TR_XE] = curSeg->angle[TR_XE] * (tdble)type;
            curBorder->angle[TR_ZS] = curSeg->angle[TR_ZS];
            curBorder->angle[TR_ZE] = curSeg->angle[TR_ZE];
            curBorder->angle[TR_CS] = curSeg->angle[TR_CS];

            switch (curSeg->type)
            {
            case TR_STR:
                curBorder->length = curSeg->length;
                curBorder->cos = curSeg->cos;
                curBorder->sin = curSeg->sin;

                switch (side)
                {
                case 1:
                    curBorder->vertex[TR_SL].x = curBorder->vertex[TR_SR].x + bsw * curSeg->rgtSideNormal.x;
                    curBorder->vertex[TR_SL].y = curBorder->vertex[TR_SR].y + bsw * curSeg->rgtSideNormal.y;
                    curBorder->vertex[TR_SL].z =
                        curBorder->vertex[TR_SR].z + (tdble)type * bsw * tan(curSeg->angle[TR_XS]);
                    x = curBorder->vertex[TR_EL].x = curBorder->vertex[TR_ER].x + bew * curSeg->rgtSideNormal.x;
                    y = curBorder->vertex[TR_EL].y = curBorder->vertex[TR_ER].y + bew * curSeg->rgtSideNormal.y;
                    z = curBorder->vertex[TR_EL].z =
                        curBorder->vertex[TR_ER].z + (tdble)type * bew * tan(curSeg->angle[TR_XE]);
                    break;
                case 0:
                    curBorder->vertex[TR_SR].x = curBorder->vertex[TR_SL].x - bsw * curSeg->rgtSideNormal.x;
                    curBorder->vertex[TR_SR].y = curBorder->vertex[TR_SL].y - bsw * curSeg->rgtSideNormal.y;
                    curBorder->vertex[TR_SR].z =
                        curBorder->vertex[TR_SL].z - (tdble)type * bsw * tan(curSeg->angle[TR_XS]);
                    x = curBorder->vertex[TR_ER].x = curBorder->vertex[TR_EL].x - bew * curSeg->rgtSideNormal.x;
                    y = curBorder->vertex[TR_ER].y = curBorder->vertex[TR_EL].y - bew * curSeg->rgtSideNormal.y;
                    z = curBorder->vertex[TR_ER].z =
                        curBorder->vertex[TR_EL].z - (tdble)type * bew * tan(curSeg->angle[TR_XE]);
                    break;
                }

                curBorder->angle[TR_YR] =
                    atan2(curBorder->vertex[TR_ER].z - curBorder->vertex[TR_SR].z, curBorder->length);
                curBorder->angle[TR_YL] =
                    atan2(curBorder->vertex[TR_EL].z - curBorder->vertex[TR_SL].z, curBorder->length);

                curBorder->Kzl = tan(curBorder->angle[TR_YR]);
                curBorder->Kzw = (curBorder->angle[TR_XE] - curBorder->angle[TR_XS]) / curBorder->length;
                curBorder->Kyl = (bew - bsw) / curBorder->length;

                curBorder->rgtSideNormal.x = curSeg->rgtSideNormal.x;
                curBorder->rgtSideNormal.y = curSeg->rgtSideNormal.y;

                TSTX(x);
                TSTY(y);
                TSTZ(z);
                break;

            case TR_LFT:
                curBorder->center.x = curSeg->center.x;
                curBorder->center.y = curSeg->center.y;

                switch (side)
                {
                case 1:
                    curBorder->radius = (tdble)(curSeg->radiusl - bsw / 2.0);
                    curBorder->radiusr = curSeg->radiusl;
                    curBorder->radiusl = curSeg->radiusl - bmax;
                    curBorder->arc = curSeg->arc;
                    curBorder->length = curBorder->radius * curBorder->arc;

                    curBorder->vertex[TR_SL].x = curBorder->vertex[TR_SR].x - bsw * cos(curBorder->angle[TR_CS]);
                    curBorder->vertex[TR_SL].y = curBorder->vertex[TR_SR].y - bsw * sin(curBorder->angle[TR_CS]);
                    curBorder->vertex[TR_SL].z =
                        curBorder->vertex[TR_SR].z + (tdble)type * bsw * tan(curSeg->angle[TR_XS]);
                    curBorder->vertex[TR_EL].x =
                        curBorder->vertex[TR_ER].x - bew * cos(curBorder->angle[TR_CS] + curBorder->arc);
                    curBorder->vertex[TR_EL].y =
                        curBorder->vertex[TR_ER].y - bew * sin(curBorder->angle[TR_CS] + curBorder->arc);
                    z = curBorder->vertex[TR_EL].z =
                        curBorder->vertex[TR_ER].z + (tdble)type * bew * tan(curSeg->angle[TR_XE]);

                    curBorder->angle[TR_YR] = atan2(curBorder->vertex[TR_ER].z - curBorder->vertex[TR_SR].z,
                                                    curBorder->arc * curBorder->radiusr);
                    curBorder->angle[TR_YL] = atan2(curBorder->vertex[TR_EL].z - curBorder->vertex[TR_SL].z,
                                                    curBorder->arc * curBorder->radiusl);

                    curBorder->Kzl = tan(curBorder->angle[TR_YR]) * curBorder->radiusr;
                    curBorder->Kzw = (curBorder->angle[TR_XE] - curBorder->angle[TR_XS]) / curBorder->arc;
                    curBorder->Kyl = (bew - bsw) / curBorder->arc;

                    /* to find the boundary */
                    al = (tdble)(curBorder->arc / 36.0);
                    alfl = curBorder->angle[TR_CS];

                    for (int j = 0; j < 36; j++)
                    {
                        alfl += al;
                        x1 = curBorder->center.x + (curBorder->radiusl) * cos(alfl); /* location of end */
                        y1 = curBorder->center.y + (curBorder->radiusl) * sin(alfl);
                        TSTX(x1);
                        TSTY(y1);
                    }

                    TSTZ(z);
                    break;

                case 0:
                    curBorder->radius = (tdble)(curSeg->radiusr + bsw / 2.0);
                    curBorder->radiusl = curSeg->radiusr;
                    curBorder->radiusr = curSeg->radiusr + bmax;
                    curBorder->arc = curSeg->arc;
                    curBorder->length = curBorder->radius * curBorder->arc;

                    curBorder->vertex[TR_SR].x = curBorder->vertex[TR_SL].x + bsw * cos(curBorder->angle[TR_CS]);
                    curBorder->vertex[TR_SR].y = curBorder->vertex[TR_SL].y + bsw * sin(curBorder->angle[TR_CS]);
                    curBorder->vertex[TR_SR].z =
                        curBorder->vertex[TR_SL].z - (tdble)type * bsw * tan(curSeg->angle[TR_XS]);
                    curBorder->vertex[TR_ER].x =
                        curBorder->vertex[TR_EL].x + bew * cos(curBorder->angle[TR_CS] + curBorder->arc);
                    curBorder->vertex[TR_ER].y =
                        curBorder->vertex[TR_EL].y + bew * sin(curBorder->angle[TR_CS] + curBorder->arc);
                    z = curBorder->vertex[TR_ER].z =
                        curBorder->vertex[TR_EL].z - (tdble)type * bew * tan(curSeg->angle[TR_XE]);

                    curBorder->angle[TR_YR] = atan2(curBorder->vertex[TR_ER].z - curBorder->vertex[TR_SR].z,
                                                    curBorder->arc * curBorder->radiusr);
                    curBorder->angle[TR_YL] = atan2(curBorder->vertex[TR_EL].z - curBorder->vertex[TR_SL].z,
                                                    curBorder->arc * curBorder->radiusl);

                    curBorder->Kzl = tan(curBorder->angle[TR_YR]) * (curBorder->radiusr);
                    curBorder->Kzw = (curBorder->angle[TR_XE] - curBorder->angle[TR_XS]) / curBorder->arc;
                    curBorder->Kyl = (bew - bsw) / curBorder->arc;

                    /* to find the boundary */
                    al = (tdble)(curBorder->arc / 36.0);
                    alfl = curBorder->angle[TR_CS];

                    for (int j = 0; j < 36; j++)
                    {
                        alfl += al;
                        x2 = curBorder->center.x + (curBorder->radiusr) * cos(alfl); /* location of end */
                        y2 = curBorder->center.y + (curBorder->radiusr) * sin(alfl);
                        TSTX(x2);
                        TSTY(y2);
                    }

                    TSTZ(z);
                    break;
                }

                break;
            case TR_RGT:
                curBorder->center.x = curSeg->center.x;
                curBorder->center.y = curSeg->center.y;

                switch (side)
                {
                case 1:
                    curBorder->radius = (tdble)(curSeg->radiusl + bsw / 2.0);
                    curBorder->radiusr = curSeg->radiusl;
                    curBorder->radiusl = curSeg->radiusl + bmax;
                    curBorder->arc = curSeg->arc;
                    curBorder->length = curBorder->radius * curBorder->arc;

                    curBorder->vertex[TR_SL].x = curBorder->vertex[TR_SR].x + bsw * cos(curBorder->angle[TR_CS]);
                    curBorder->vertex[TR_SL].y = curBorder->vertex[TR_SR].y + bsw * sin(curBorder->angle[TR_CS]);
                    curBorder->vertex[TR_SL].z =
                        curBorder->vertex[TR_SR].z + (tdble)type * bsw * tan(curSeg->angle[TR_XS]);
                    curBorder->vertex[TR_EL].x =
                        curBorder->vertex[TR_ER].x + bew * cos(curBorder->angle[TR_CS] - curBorder->arc);
                    curBorder->vertex[TR_EL].y =
                        curBorder->vertex[TR_ER].y + bew * sin(curBorder->angle[TR_CS] - curBorder->arc);
                    z = curBorder->vertex[TR_EL].z =
                        curBorder->vertex[TR_ER].z + (tdble)type * bew * tan(curSeg->angle[TR_XE]);

                    curBorder->angle[TR_YR] = atan2(curBorder->vertex[TR_ER].z - curBorder->vertex[TR_SR].z,
                                                    curBorder->arc * curBorder->radiusr);
                    curBorder->angle[TR_YL] = atan2(curBorder->vertex[TR_EL].z - curBorder->vertex[TR_SL].z,
                                                    curBorder->arc * curBorder->radiusl);

                    curBorder->Kzl = tan(curBorder->angle[TR_YR]) * curBorder->radiusr;
                    curBorder->Kzw = (curBorder->angle[TR_XE] - curBorder->angle[TR_XS]) / curBorder->arc;
                    curBorder->Kyl = (bew - bsw) / curBorder->arc;

                    /* to find the boundary */
                    al = (tdble)(curBorder->arc / 36.0);
                    alfl = curBorder->angle[TR_CS];

                    for (int j = 0; j < 36; j++)
                    {
                        alfl -= al;
                        x1 = curBorder->center.x + (curBorder->radiusl) * cos(alfl); /* location of end */
                        y1 = curBorder->center.y + (curBorder->radiusl) * sin(alfl);
                        TSTX(x1);
                        TSTY(y1);
                    }

                    TSTZ(z);
                    break;

                case 0:
                    curBorder->radius = (tdble)(curSeg->radiusr - bsw / 2.0);
                    curBorder->radiusl = curSeg->radiusr;
                    curBorder->radiusr = curSeg->radiusr - bmax;
                    curBorder->arc = curSeg->arc;
                    curBorder->length = curBorder->radius * curBorder->arc;

                    curBorder->vertex[TR_SR].x = curBorder->vertex[TR_SL].x - bsw * cos(curBorder->angle[TR_CS]);
                    curBorder->vertex[TR_SR].y = curBorder->vertex[TR_SL].y - bsw * sin(curBorder->angle[TR_CS]);
                    curBorder->vertex[TR_SR].z =
                        curBorder->vertex[TR_SL].z - (tdble)type * bsw * tan(curSeg->angle[TR_XS]);
                    curBorder->vertex[TR_ER].x =
                        curBorder->vertex[TR_EL].x - bew * cos(curBorder->angle[TR_CS] - curBorder->arc);
                    curBorder->vertex[TR_ER].y =
                        curBorder->vertex[TR_EL].y - bew * sin(curBorder->angle[TR_CS] - curBorder->arc);
                    z = curBorder->vertex[TR_ER].z =
                        curBorder->vertex[TR_EL].z - (tdble)type * bew * tan(curSeg->angle[TR_XE]);

                    curBorder->angle[TR_YR] = atan2(curBorder->vertex[TR_ER].z - curBorder->vertex[TR_SR].z,
                                                    curBorder->arc * curBorder->radiusr);
                    curBorder->angle[TR_YL] = atan2(curBorder->vertex[TR_EL].z - curBorder->vertex[TR_SL].z,
                                                    curBorder->arc * curBorder->radiusl);

                    curBorder->Kzl = tan(curBorder->angle[TR_YR]) * (curBorder->radiusr);
                    curBorder->Kzw = (curBorder->angle[TR_XE] - curBorder->angle[TR_XS]) / curBorder->arc;
                    curBorder->Kyl = (bew - bsw) / curBorder->arc;

                    /* to find the boundary */
                    al = (tdble)(curBorder->arc / 36.0);
                    alfl = curBorder->angle[TR_CS];

                    for (int j = 0; j < 36; j++)
                    {
                        alfl -= al;
                        x2 = curBorder->center.x + (curBorder->radiusr) * cos(alfl); /* location of end */
                        y2 = curBorder->center.y + (curBorder->radiusr) * sin(alfl);
                        TSTX(x2);
                        TSTY(y2);
                    }

                    TSTZ(z);
                    break;
                }
                break;
            }

            // how much the height changes per unit of toStart, like Kyl
            curBorder->Kyh = (beh - bsh) / (curSeg->type == TR_STR ? curBorder->length : curBorder->arc);

            curSeg = curBorder;
        }

        /* Sides */
        if ((sw != 0.0) || (ew != 0))
        {
            curSide = (tTrackSeg *)calloc(1, sizeof(tTrackSeg));

            if (side == 1)
            {
                curSeg->lside = curSide;
                curSide->vertex[TR_SR] = curSeg->vertex[TR_SL];
                curSide->vertex[TR_ER] = curSeg->vertex[TR_EL];
                curSide->type2 = TR_LSIDE;
            }
            else
            {
                curSeg->rside = curSide;
                curSide->vertex[TR_SL] = curSeg->vertex[TR_SR];
                curSide->vertex[TR_EL] = curSeg->vertex[TR_ER];
                curSide->type2 = TR_RSIDE;
            }

            type = sideBankType[side];
            curSide->name = curSeg->name;
            curSide->id = curSeg->id;
            curSide->startWidth = sw;
            curSide->endWidth = ew;
            curSide->width = minWidth = MIN(sw, ew);
            curSide->type = curSeg->type;
            curSide->surface = sideSurface[side];
            curSide->envIndex = envIndex;
            curSide->DoVfactor = DoVfactor;
            curSide->angle[TR_XS] = curSeg->angle[TR_XS] * (tdble)type;
            curSide->angle[TR_XE] = curSeg->angle[TR_XE] * (tdble)type;
            curSide->angle[TR_ZS] = curSeg->angle[TR_ZS];
            curSide->angle[TR_ZE] = curSeg->angle[TR_ZE];
            curSide->angle[TR_CS] = curSeg->angle[TR_CS];

            // The side's inner edge is the outer edge of curSeg (a border or the
            // main track). If that is a tapered border, or the track's width
            // changes, the inner edge drifts.
            curSide->Kyi = InnerDrift(curSeg, side);

            // Inner edge radius at the start of the segment. Next to a border, use
            // the border's start width (its stored outer radius is the max-width
            // extent); next to the main track keep the stored radius.
            const bool onBorder = (curSeg->type2 == TR_LBORDER) || (curSeg->type2 == TR_RBORDER);
            tdble innerR;

            // Widest extent of the outer edge, measured from the inner edge at the
            // start (used for the outer radius / bounding box). Includes the drift
            // of the inner edge when it follows a tapered border.
            // including how far the inner edge drifts over the step, as curSide->Kyi
            // has it (written so a track of one width rounds as it always has)
            sideDrift = curSide->Kyi * (curSeg->type == TR_STR ? curSeg->length : curSeg->arc);
            if (onBorder)
                maxWidth = MAX(sw, ew + curSeg->endWidth - curSeg->startWidth + curSeg->Kyi * (curSeg->type == TR_STR ? curSeg->length : curSeg->arc));
            else
                maxWidth = MAX(sw, ew + sideDrift);

            switch (curSeg->type)
            {
            case TR_STR:
                curSide->length = curSeg->length;
                curSide->cos = curSeg->cos;
                curSide->sin = curSeg->sin;

                switch (side)
                {
                case 1:
                    curSide->vertex[TR_SL].x = curSide->vertex[TR_SR].x + sw * curSeg->rgtSideNormal.x;
                    curSide->vertex[TR_SL].y = curSide->vertex[TR_SR].y + sw * curSeg->rgtSideNormal.y;
                    curSide->vertex[TR_SL].z = curSide->vertex[TR_SR].z + (tdble)type * sw * tan(curSeg->angle[TR_XS]);
                    x = curSide->vertex[TR_EL].x = curSide->vertex[TR_ER].x + ew * curSeg->rgtSideNormal.x;
                    y = curSide->vertex[TR_EL].y = curSide->vertex[TR_ER].y + ew * curSeg->rgtSideNormal.y;
                    z = curSide->vertex[TR_EL].z =
                        curSide->vertex[TR_ER].z + (tdble)type * ew * tan(curSeg->angle[TR_XE]);
                    break;
                case 0:
                    curSide->vertex[TR_SR].x = curSide->vertex[TR_SL].x - sw * curSeg->rgtSideNormal.x;
                    curSide->vertex[TR_SR].y = curSide->vertex[TR_SL].y - sw * curSeg->rgtSideNormal.y;
                    curSide->vertex[TR_SR].z = curSide->vertex[TR_SL].z - (tdble)type * sw * tan(curSeg->angle[TR_XS]);
                    x = curSide->vertex[TR_ER].x = curSide->vertex[TR_EL].x - ew * curSeg->rgtSideNormal.x;
                    y = curSide->vertex[TR_ER].y = curSide->vertex[TR_EL].y - ew * curSeg->rgtSideNormal.y;
                    z = curSide->vertex[TR_ER].z =
                        curSide->vertex[TR_EL].z - (tdble)type * ew * tan(curSeg->angle[TR_XE]);
                    break;
                }

                curSide->angle[TR_YR] = atan2(curSide->vertex[TR_ER].z - curSide->vertex[TR_SR].z, curSide->length);
                curSide->angle[TR_YL] = atan2(curSide->vertex[TR_EL].z - curSide->vertex[TR_SL].z, curSide->length);

                curSide->Kzl = tan(curSide->angle[TR_YR]);
                curSide->Kzw = (curSide->angle[TR_XE] - curSide->angle[TR_XS]) / curSide->length;
                curSide->Kyl = (ew - sw) / curSide->length;

                curSide->rgtSideNormal.x = curSeg->rgtSideNormal.x;
                curSide->rgtSideNormal.y = curSeg->rgtSideNormal.y;

                TSTX(x);
                TSTY(y);
                TSTZ(z);
                break;

            case TR_LFT:
                curSide->center.x = curSeg->center.x;
                curSide->center.y = curSeg->center.y;

                switch (side)
                {
                case 1:
                    innerR = onBorder ? curSeg->radiusr - curSeg->startWidth : curSeg->radiusl;
                    curSide->radius = (tdble)(innerR - sw / 2.0);
                    curSide->radiusr = innerR;
                    curSide->radiusl = innerR - maxWidth;
                    curSide->arc = curSeg->arc;
                    curSide->length = curSide->radius * curSide->arc;

                    curSide->vertex[TR_SL].x = curSide->vertex[TR_SR].x - sw * cos(curSide->angle[TR_CS]);
                    curSide->vertex[TR_SL].y = curSide->vertex[TR_SR].y - sw * sin(curSide->angle[TR_CS]);
                    curSide->vertex[TR_SL].z = curSide->vertex[TR_SR].z + (tdble)type * sw * tan(curSeg->angle[TR_XS]);
                    curSide->vertex[TR_EL].x =
                        curSide->vertex[TR_ER].x - ew * cos(curSide->angle[TR_CS] + curSide->arc);
                    curSide->vertex[TR_EL].y =
                        curSide->vertex[TR_ER].y - ew * sin(curSide->angle[TR_CS] + curSide->arc);
                    z = curSide->vertex[TR_EL].z =
                        curSide->vertex[TR_ER].z + (tdble)type * ew * tan(curSeg->angle[TR_XE]);

                    curSide->angle[TR_YR] =
                        atan2(curSide->vertex[TR_ER].z - curSide->vertex[TR_SR].z, curSide->arc * curSide->radiusr);
                    curSide->angle[TR_YL] =
                        atan2(curSide->vertex[TR_EL].z - curSide->vertex[TR_SL].z, curSide->arc * curSide->radiusl);

                    curSide->Kzl = tan(curSide->angle[TR_YR]) * curSide->radiusr;
                    curSide->Kzw = (curSide->angle[TR_XE] - curSide->angle[TR_XS]) / curSide->arc;
                    curSide->Kyl = (ew - sw) / curSide->arc;

                    /* to find the boundary */
                    al = (tdble)(curSide->arc / 36.0);
                    alfl = curSide->angle[TR_CS];

                    for (int j = 0; j < 36; j++)
                    {
                        alfl += al;
                        x2 = curSide->center.x + (curSide->radiusl) * cos(alfl);
                        y2 = curSide->center.y + (curSide->radiusl) * sin(alfl);
                        TSTX(x2);
                        TSTY(y2);
                    }

                    TSTZ(z);
                    break;

                case 0:
                    innerR = onBorder ? curSeg->radiusl + curSeg->startWidth : curSeg->radiusr;
                    curSide->radius = (tdble)(innerR + sw / 2.0);
                    curSide->radiusl = innerR;
                    curSide->radiusr = innerR + maxWidth;
                    curSide->arc = curSeg->arc;
                    curSide->length = curSide->radius * curSide->arc;

                    curSide->vertex[TR_SR].x = curSide->vertex[TR_SL].x + sw * cos(curSide->angle[TR_CS]);
                    curSide->vertex[TR_SR].y = curSide->vertex[TR_SL].y + sw * sin(curSide->angle[TR_CS]);
                    curSide->vertex[TR_SR].z = curSide->vertex[TR_SL].z - (tdble)type * sw * tan(curSeg->angle[TR_XS]);
                    curSide->vertex[TR_ER].x =
                        curSide->vertex[TR_EL].x + ew * cos(curSide->angle[TR_CS] + curSide->arc);
                    curSide->vertex[TR_ER].y =
                        curSide->vertex[TR_EL].y + ew * sin(curSide->angle[TR_CS] + curSide->arc);
                    z = curSide->vertex[TR_ER].z =
                        curSide->vertex[TR_EL].z - (tdble)type * ew * tan(curSeg->angle[TR_XE]);

                    curSide->angle[TR_YR] =
                        atan2(curSide->vertex[TR_ER].z - curSide->vertex[TR_SR].z, curSide->arc * curSide->radiusr);
                    curSide->angle[TR_YL] =
                        atan2(curSide->vertex[TR_EL].z - curSide->vertex[TR_SL].z, curSide->arc * curSide->radiusl);

                    curSide->Kzl = tan(curSide->angle[TR_YR]) * (curSide->radiusr);
                    curSide->Kzw = (curSide->angle[TR_XE] - curSide->angle[TR_XS]) / curSide->arc;
                    curSide->Kyl = (ew - sw) / curSide->arc;

                    /* to find the boundary */
                    al = (tdble)(curSide->arc / 36.0);
                    alfl = curSide->angle[TR_CS];

                    for (int j = 0; j < 36; j++)
                    {
                        alfl += al;
                        x2 = curSide->center.x + (curSide->radiusr) * cos(alfl);
                        y2 = curSide->center.y + (curSide->radiusr) * sin(alfl);
                        TSTX(x2);
                        TSTY(y2);
                    }

                    TSTZ(z);
                    break;
                }

                break;
            case TR_RGT:
                curSide->center.x = curSeg->center.x;
                curSide->center.y = curSeg->center.y;

                switch (side)
                {
                case 1:
                    innerR = onBorder ? curSeg->radiusr + curSeg->startWidth : curSeg->radiusl;
                    curSide->radius = (tdble)(innerR + sw / 2.0);
                    curSide->radiusr = innerR;
                    curSide->radiusl = innerR + maxWidth;
                    curSide->arc = curSeg->arc;
                    curSide->length = curSide->radius * curSide->arc;

                    curSide->vertex[TR_SL].x = curSide->vertex[TR_SR].x + sw * cos(curSide->angle[TR_CS]);
                    curSide->vertex[TR_SL].y = curSide->vertex[TR_SR].y + sw * sin(curSide->angle[TR_CS]);
                    curSide->vertex[TR_SL].z = curSide->vertex[TR_SR].z + (tdble)type * sw * tan(curSeg->angle[TR_XS]);
                    curSide->vertex[TR_EL].x =
                        curSide->vertex[TR_ER].x + ew * cos(curSide->angle[TR_CS] - curSide->arc);
                    curSide->vertex[TR_EL].y =
                        curSide->vertex[TR_ER].y + ew * sin(curSide->angle[TR_CS] - curSide->arc);
                    z = curSide->vertex[TR_EL].z =
                        curSide->vertex[TR_ER].z + (tdble)type * ew * tan(curSeg->angle[TR_XE]);

                    curSide->angle[TR_YR] =
                        atan2(curSide->vertex[TR_ER].z - curSide->vertex[TR_SR].z, curSide->arc * curSide->radiusr);
                    curSide->angle[TR_YL] =
                        atan2(curSide->vertex[TR_EL].z - curSide->vertex[TR_SL].z, curSide->arc * curSide->radiusl);

                    curSide->Kzl = tan(curSide->angle[TR_YR]) * curSide->radiusr;
                    curSide->Kzw = (curSide->angle[TR_XE] - curSide->angle[TR_XS]) / curSide->arc;
                    curSide->Kyl = (ew - sw) / curSide->arc;

                    /* to find the boundary */
                    al = (tdble)(curSide->arc / 36.0);
                    alfl = curSide->angle[TR_CS];

                    for (int j = 0; j < 36; j++)
                    {
                        alfl -= al;
                        x1 = curSide->center.x + (curSide->radiusl) * cos(alfl); /* location of end */
                        y1 = curSide->center.y + (curSide->radiusl) * sin(alfl);
                        TSTX(x1);
                        TSTY(y1);
                    }

                    TSTZ(z);
                    break;

                case 0:
                    innerR = onBorder ? curSeg->radiusl - curSeg->startWidth : curSeg->radiusr;
                    curSide->radius = (tdble)(innerR - sw / 2.0);
                    curSide->radiusl = innerR;
                    curSide->radiusr = innerR - maxWidth;
                    curSide->arc = curSeg->arc;
                    curSide->length = curSide->radius * curSide->arc;

                    curSide->vertex[TR_SR].x = curSide->vertex[TR_SL].x - sw * cos(curSide->angle[TR_CS]);
                    curSide->vertex[TR_SR].y = curSide->vertex[TR_SL].y - sw * sin(curSide->angle[TR_CS]);
                    curSide->vertex[TR_SR].z = curSide->vertex[TR_SL].z - (tdble)type * sw * tan(curSeg->angle[TR_XS]);
                    curSide->vertex[TR_ER].x =
                        curSide->vertex[TR_EL].x - ew * cos(curSide->angle[TR_CS] - curSide->arc);
                    curSide->vertex[TR_ER].y =
                        curSide->vertex[TR_EL].y - ew * sin(curSide->angle[TR_CS] - curSide->arc);
                    z = curSide->vertex[TR_ER].z =
                        curSide->vertex[TR_EL].z - (tdble)type * ew * tan(curSeg->angle[TR_XE]);

                    curSide->angle[TR_YR] =
                        atan2(curSide->vertex[TR_ER].z - curSide->vertex[TR_SR].z, curSide->arc * curSide->radiusr);
                    curSide->angle[TR_YL] =
                        atan2(curSide->vertex[TR_EL].z - curSide->vertex[TR_SL].z, curSide->arc * curSide->radiusl);

                    curSide->Kzl = tan(curSide->angle[TR_YR]) * (curSide->radiusr);
                    curSide->Kzw = (curSide->angle[TR_XE] - curSide->angle[TR_XS]) / curSide->arc;
                    curSide->Kyl = (ew - sw) / curSide->arc;

                    /* to find the boundary */
                    al = (tdble)(curSide->arc / 36.0);
                    alfl = curSide->angle[TR_CS];

                    for (int j = 0; j < 36; j++)
                    {
                        alfl -= al;
                        x2 = curSide->center.x + (curSide->radiusr) * cos(alfl); /* location of end */
                        y2 = curSide->center.y + (curSide->radiusr) * sin(alfl);
                        TSTX(x2);
                        TSTY(y2);
                    }

                    TSTZ(z);
                    break;
                }
                break;
            }

            // its outer edge raised by the side's heights, changing linearly along the
            // segment's steps, on top of what its inner edge and its tilt give it, as a
            // curb's height is on top of the road's edge; then its tilt and slopes from
            // its corners
            if (sideHasHeights[side])
            {
                const tdble a = sideStartHeight[side], b = sideEndHeight[side];
                curSide->vertex[side == TR_SIDE_RGT ? TR_SR : TR_SL].z += a + (b - a) * (tdble)curStep / (tdble)steps;
                curSide->vertex[side == TR_SIDE_RGT ? TR_ER : TR_EL].z += a + (b - a) * (tdble)(curStep + 1) / (tdble)steps;
                SideSlopes(curSide);
                TSTZ(curSide->vertex[side == TR_SIDE_RGT ? TR_SR : TR_SL].z);
                TSTZ(curSide->vertex[side == TR_SIDE_RGT ? TR_ER : TR_EL].z);
                raisedSides.push_back(curSide);
            }
        }

        /* Barrier */
        curBarrier = (tTrackBarrier *)malloc(sizeof(tTrackBarrier));

        if (!curBarrier)
        {
            GfFatal("AddSides: memory allocation error");
        }

        curBarrier->style = barrierStyle[side];
        curBarrier->width = barrierWidth[side];
        curBarrier->height = barrierHeight[side];
        curBarrier->surface = barrierSurface[side];

        // Compute normal of barrier for side collisions.
        tTrackSeg *bseg = mSeg;
        int bstart, bend;
        float bsign;

        if (side == TR_SIDE_LFT)
        {
            bstart = TR_SL;
            bend = TR_EL;
            bsign = -1.0f;
        }
        else
        {
            bstart = TR_SR;
            bend = TR_ER;
            bsign = 1.0f;
        }

        while (bseg->side[side] != NULL)
        {
            bseg = bseg->side[side];
        }

        vec2f n(-(bseg->vertex[bend].y - bseg->vertex[bstart].y) * bsign,
                (bseg->vertex[bend].x - bseg->vertex[bstart].x) * bsign);

        n.normalize();
        curBarrier->normal = n;

        mSeg->barrier[side] = curBarrier;
    }
}

//
// InitPits
// Tries to discover each specific pit segment, like entry/exit,
// start/end, pit building start.
//
// @param theTrack pointer to the track structure
// @param TrackHandle handle of the track XML file
// @return true on success
static bool InitPits(tTrack *theTrack, void *TrackHandle)
{
    // Set each pit-related ptr to initial value
    pitEntrySeg = NULL;
    pitExitSeg = NULL;
    pitStart = NULL;
    pitBuildingsStart = NULL;
    pitBuildingsEnd = NULL;
    pitEnd = NULL;

    // Search for the pit section in the track XML file
    pits = &(theTrack->pits);
    snprintf(path2, sizeof(path2), "%s/%s", TRK_SECT_MAIN, TRK_SECT_PITS);
    char *segName = GfParmGetStrNC(TrackHandle, path2, TRK_ATT_ENTRY, NULL);

    // If there exists a pit section, we search and set each ptr
    // to the appropriate part of the pit.
    bool found = false;

    if (segName != 0)
    {
        // Search for pit entry
        snprintf(path, sizeof(path), "%s/%s/%s", TRK_SECT_MAIN, TRK_LST_SEGMENTS, segName);
        int segId = (int)GfParmGetNum(TrackHandle, path, TRK_ATT_ID, (char *)NULL, -1);
        pitEntrySeg = theTrack->seg;

        for (int i = 0; i <= theTrack->nseg; i++)
        {
            if (pitEntrySeg->id == segId)
            {
                found = true;
            }
            else if (found)
            {
                pitEntrySeg = pitEntrySeg->next;
                break;
            }
            pitEntrySeg = pitEntrySeg->prev;
        } // for i

        if (found)
            GfOut("PitEntry: %s\n", pitEntrySeg->name);
        else
            pitEntrySeg = NULL;

        // Search for pit exit
        segName = GfParmGetStrNC(TrackHandle, path2, TRK_ATT_EXIT, NULL);

        if (segName != 0)
        {
            /* Search backward the last segment with that name */
            pitExitSeg = theTrack->seg; /* last track segment */
            found = false;

            for (int i = 0; i <= theTrack->nseg; i++)
            {
                /* set the flag on the last segment of pit_exit */
                if (!strcmp(segName, pitExitSeg->name))
                {
                    found = true;
                    break;
                }
                pitExitSeg = pitExitSeg->prev;
            }

            if (found)
                GfOut("PitExit: %s\n", pitExitSeg->name);
            else
                pitExitSeg = NULL;
        }

        // Search for pits start
        segName = GfParmGetStrNC(TrackHandle, path2, TRK_ATT_START, NULL);

        if (segName != 0)
        {
            pitStart = theTrack->seg;
            found = false;

            for (int i = 0; i <= theTrack->nseg; i++)
            {
                if (!strcmp(segName, pitStart->name))
                {
                    found = true;
                }
                else if (found)
                {
                    pitStart = pitStart->next;
                    break;
                }
                pitStart = pitStart->prev;
            }

            if (!found)
            {
                pitStart = NULL;
            }
        }

        if (pitStart != NULL)
        {
            GfOut("PitStart: %s\n", pitStart->name);

            // Search for pit buildings start
            segName = GfParmGetStrNC(TrackHandle, path2, TRK_ATT_BUILDINGS_START, NULL);

            if (segName != 0)
            {
                pitBuildingsStart = theTrack->seg;
                found = false;

                for (int i = 0; i <= theTrack->nseg; i++)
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
                    pitBuildingsStart = pitStart;
                }
            }
            else
            {
                pitBuildingsStart = pitStart;
            }
            GfOut("PitBuildingStart: %s\n", pitBuildingsStart->name);
        }

        // Search for pits end
        segName = GfParmGetStrNC(TrackHandle, path2, TRK_ATT_END, NULL);

        if (segName != 0)
        {
            /* Search backward the last segment with that name */
            pitEnd = theTrack->seg; /* last track segment */
            found = false;

            for (int i = 0; i <= theTrack->nseg; i++)
            {
                if (!strcmp(segName, pitEnd->name))
                {
                    found = true;
                    break;
                }
                pitEnd = pitEnd->prev;
            }

            if (!found)
            {
                pitEnd = NULL;
            }
        }

        if (pitEnd != NULL)
        {
            GfOut("PitEnd: %s\n", pitEnd->name);

            // Search for pit buildings end
            segName = GfParmGetStrNC(TrackHandle, path2, TRK_ATT_BUILDINGS_STOP, NULL);

            if (segName != 0)
            {
                /* Search backward the last segment with that name */
                pitBuildingsEnd = theTrack->seg; /* last track segment */
                found = false;

                for (int i = 0; i <= theTrack->nseg; i++)
                {
                    if (!strcmp(segName, pitBuildingsEnd->name))
                    {
                        found = true;
                        break;
                    }
                    pitBuildingsEnd = pitBuildingsEnd->prev;
                }

                if (!found)
                {
                    pitBuildingsEnd = pitEnd;
                }
            }
            else
            {
                pitBuildingsEnd = pitEnd;
            }
            GfOut("PitBuildingsEnd: %s\n", pitBuildingsEnd->name);
        }

        // Decide which side the pit is located
        const char *paramVal = GfParmGetStr(TrackHandle, path2, TRK_ATT_SIDE, "right");
        pits->side = (strcmp(paramVal, "right") == 0) ? TR_RGT : TR_LFT;

        // Set pitlane speed limit
        pits->speedLimit = GfParmGetNum(TrackHandle, path2, TRK_ATT_SPD_LIM, (char *)NULL, 25.0);

        // Decide pit style
        pits->type = (int)GfParmGetNum(TrackHandle, path2, TRK_ATT_PIT_STYLE, NULL, TR_PIT_ON_TRACK_SIDE);
        GfOut("track4:: Pit style: %d\n", pits->type);

        if ((pitEntrySeg != NULL) && (pitExitSeg != NULL) && (pitStart != NULL) && (pitEnd != NULL))
        {
            pits->pitEntry = pitEntrySeg;
            pits->pitExit = pitExitSeg;
            pits->pitStart = pitStart;
            pits->pitEnd = pitEnd;
            pitEntrySeg->raceInfo |= TR_PITENTRY;
            pitExitSeg->raceInfo |= TR_PITEXIT;
            pits->len = GfParmGetNum(TrackHandle, path2, TRK_ATT_LEN, (char *)NULL, 15.0);
            pits->width = GfParmGetNum(TrackHandle, path2, TRK_ATT_WIDTH, (char *)NULL, 5.0);
            pits->pitindicator = (int)GfParmGetNum(TrackHandle, path2, TRK_ATT_PIT_INDICATOR, (char *)NULL, 0.0);
            found = true;
        }
        else
        {
            found = false;
        }
    } // if segName != 0

    return found;
} // InitPits

//
// AddPitDoors
// Decides the locations of pit buildings and doors.
// It is only used to draw the pit doors later in GrScene,
// as the pit buildings are drawn statically by Trackgen.
//
// @param theTrack pointer to the track structure
// @param TrackHandle handle of the track XML file
// @param found if InitPits found each pit segment OK
static void AddPitDoors(tTrack *theTrack, void *TrackHandle, bool found)
{
    tTrackSeg *curSeg;
    tTrackSeg *curSeg2;
    tTrackSeg *mSeg;
    tTrackSeg *curPitSeg = NULL;

    if (found)
    {
        switch (pits->type)
        {
        case TR_PIT_NO_BUILDING:
        case TR_PIT_ON_TRACK_SIDE:
        {   // dummy for eliminating warnings of locally declared variables cross-jumping with
            // cases
            pits->nPitSeg = 0;

            // If undefined used defaults
            if (pitBuildingsStart == NULL)
                pitBuildingsStart = pitStart;

            if (pitBuildingsEnd == NULL)
                pitBuildingsEnd = pitEnd;

            if (pitBuildingsStart->lgfromstart > pitBuildingsEnd->lgfromstart)
            {
                pits->nPitSeg = (int)((theTrack->length - pitBuildingsStart->lgfromstart +
                                       pitBuildingsEnd->lgfromstart + pitBuildingsEnd->length + pits->len / 2.0) /
                                      pits->len);
            }
            else
            {
                pits->nPitSeg = (int)((pitBuildingsEnd->lgfromstart + pitBuildingsEnd->length -
                                       pitBuildingsStart->lgfromstart + pits->len / 2.0) /
                                      pits->len);
            }

            pits->nMaxPits = MIN(pits->nPitSeg, (int)GfParmGetNum(TrackHandle, path2, TRK_ATT_MAX_PITS, (char *)NULL,
                                                                  (tdble)pits->nPitSeg));
            pits->driversPits = (tTrackOwnPit *)calloc(pits->nMaxPits, sizeof(tTrackOwnPit));

            mSeg = pitBuildingsStart->prev;
            // mSeg = mSeg->next;

            bool changeSeg = true;
            tdble offset = 0;
            tdble mainWidth = 0;
            tTrackSeg *pitBorderSeg = NULL; // border between track and pit lane, if any
            tdble toStart = 0;
            int i = 0;
            while (i < pits->nMaxPits)
            {
                if (changeSeg)
                {
                    changeSeg = false;
                    pitBorderSeg = NULL;
                    mSeg = mSeg->next;

                    if (toStart >= mSeg->length)
                    {
                        toStart -= mSeg->length;
                        changeSeg = true;
                        continue;
                    }

                    switch (pits->side)
                    {
                    case TR_RGT:
                        curPitSeg = mSeg->rside;
                        if (curPitSeg->rside)
                        {
                            pitBorderSeg = curPitSeg;
                            curPitSeg = curPitSeg->rside;
                        }
                        break;

                    case TR_LFT:
                        curPitSeg = mSeg->lside;
                        if (curPitSeg->lside)
                        {
                            pitBorderSeg = curPitSeg;
                            curPitSeg = curPitSeg->lside;
                        }
                        break;
                    } // switch pits->side
                }     // if changeSeg

                pits->driversPits[i].pos.type = TR_LPOS_MAIN;
                // NB: TR_LPOS_MAIN not handled by RtTrackLocal2Global!
                // It is coincidentally equal to TR_TORIGHT, that's why it works.
                // Should clear up.
                pits->driversPits[i].pos.seg = mSeg;

                // RtTrackLocal2Global expects toStart as a length in meters for straight,
                // and as an angle in radian for curves
                // TODO(kilo)
                // Proper handling of this should enable non-linear pitlanes.
                // Postponed after 2.0
#if 0
                        tdble pitCenter = toStart + pits->len / 2.0f;
                        switch(mSeg->type) {
                            case TR_STR:
                                pits->driversPits[i].pos.toStart = pitCenter;
                                break;

                            case TR_LFT:
                            case TR_RGT:
                                pits->driversPits[i].pos.toStart = pitCenter / mSeg->radius;
                                break;
                        }
#endif
                // TODO(kilo) get rid of following 3 lines when above feature is ready
                pits->driversPits[i].pos.seg = mSeg;
                pits->driversPits[i].pos.toStart = (tdble)(toStart + pits->len / 2.0);
                GfLogDebug("toStart: %s %.2f ", mSeg->name, pits->driversPits[i].pos.toStart);

                // The border may be tapered, so measure it at this pit rather than
                // using its (minimum) width. Sampled at the same toStart as the side.
                offset = pitBorderSeg ? RtTrackGetWidth(pitBorderSeg, toStart) : 0;
                // the track's width there (variable track width): toStart is in meters
                mainWidth = RtTrackGetWidth(mSeg, mSeg->type == TR_STR ? toStart : toStart / mSeg->radius);

                switch (pits->side)
                {
                case TR_RGT:
                    pits->driversPits[i].pos.toRight =
                        -offset - RtTrackGetWidth(curPitSeg, toStart) + pits->width / 2.0f;
                    pits->driversPits[i].pos.toLeft = mainWidth - pits->driversPits[i].pos.toRight;
                    pits->driversPits[i].pos.toMiddle = mainWidth / 2.0f - pits->driversPits[i].pos.toRight;
                    break;

                case TR_LFT:
                    pits->driversPits[i].pos.toLeft =
                        -offset - RtTrackGetWidth(curPitSeg, toStart) + pits->width / 2.0f;
                    pits->driversPits[i].pos.toRight = mainWidth - pits->driversPits[i].pos.toLeft;
                    pits->driversPits[i].pos.toMiddle = mainWidth / 2.0f - pits->driversPits[i].pos.toLeft;
                    break;
                } // switch pits->side

                toStart += pits->len;
                if (toStart >= mSeg->length)
                {
                    toStart -= mSeg->length;
                    changeSeg = true;
                }

                i++;
            } // while i
            GfLogDebug("\n");

            // Setup pit speed limit
            for (mSeg = pitStart->prev; mSeg != pitEnd->next->next; mSeg = mSeg->next)
            {
                curSeg = curSeg2 = NULL;

                switch (pits->side)
                {
                case TR_RGT:
                    curSeg = mSeg->rside;

                    if (curSeg)
                        curSeg2 = curSeg->rside;
                    break;

                case TR_LFT:
                    curSeg = mSeg->lside;

                    if (curSeg)
                        curSeg2 = curSeg->lside;
                    break;
                }

                if ((mSeg != pitStart->prev) && (mSeg != pitEnd->next))
                {
                    if (curSeg)
                    {
                        curSeg->raceInfo |= TR_PIT | TR_SPEEDLIMIT;

                        if (curSeg2)
                        {
                            curSeg2->raceInfo |= TR_PIT | TR_SPEEDLIMIT;
                        }
                    }
                }
                else if (mSeg == pitStart->prev)
                {
                    if (curSeg)
                    {
                        curSeg->raceInfo |= TR_PITSTART;
                        if (curSeg2)
                        {
                            curSeg2->raceInfo |= TR_PITSTART;
                        }
                    }
                }
                else if (mSeg == pitEnd->next)
                {
                    if (curSeg)
                    {
                        curSeg->raceInfo |= TR_PITEND;
                        if (curSeg2)
                        {
                            curSeg2->raceInfo |= TR_PITEND;
                        }
                    }
                }
            }
        } // dummy
        break;

        case TR_PIT_ON_SEPARATE_PATH:
            // NOT IMPLEMENTED YET
            break;

        case TR_PIT_NONE:
            // No action needed
            break;
        } // switch pits->type
    }     // if found

    for (mSeg = pitBuildingsStart; mSeg != pitBuildingsEnd; mSeg = mSeg->next)
    {
        switch (pits->side)
        {
        case TR_RGT:
            mSeg->barrier[0]->style = TR_PITBUILDING;
            curSeg = mSeg->rside;

            if (curSeg)
            {
                curSeg2 = curSeg->rside;

                if (curSeg2 != NULL)
                    curSeg2->raceInfo |= TR_PITBUILD;
            }

            GfLogDebug("%s: mSeg->barrier[0]->style = TR_PITBUILDING\n", mSeg->name);
            break;

        case TR_LFT:
            mSeg->barrier[1]->style = TR_PITBUILDING;
            curSeg = mSeg->lside;

            if (curSeg)
            {
                curSeg2 = curSeg->lside;

                if (curSeg2 != NULL)
                    curSeg2->raceInfo |= TR_PITBUILD;
            }

            GfLogDebug("%s: mSeg->barrier[1]->style = TR_PITBUILDING\n", mSeg->name);
            break;
        } // switch pits->side
    }     // for mSeg
}

static void normSeg(tTrackSeg *curSeg)
{
    curSeg->vertex[TR_SR].x -= xmin;
    curSeg->vertex[TR_SR].y -= ymin;
    curSeg->vertex[TR_SR].z -= zmin;
    curSeg->vertex[TR_SL].x -= xmin;
    curSeg->vertex[TR_SL].y -= ymin;
    curSeg->vertex[TR_SL].z -= zmin;
    curSeg->vertex[TR_ER].x -= xmin;
    curSeg->vertex[TR_ER].y -= ymin;
    curSeg->vertex[TR_ER].z -= zmin;
    curSeg->vertex[TR_EL].x -= xmin;
    curSeg->vertex[TR_EL].y -= ymin;
    curSeg->vertex[TR_EL].z -= zmin;
    curSeg->center.x -= xmin;
    curSeg->center.y -= ymin;
}

static void CreateSegRing(void *TrackHandle, tTrack *theTrack, tTrackSeg *start, tTrackSeg *end, int ext)
{
    int segread, curindex;
    tdble radius, radiusend = 0, dradius;
    tdble innerradius;
    tdble arc;
    tdble length;
    tTrackSeg *curSeg;
    tTrackSeg *root;
    tdble alf;
    tdble xr, yr, newxr, newyr;
    tdble xl, yl, newxl, newyl;
    tdble cenx, ceny;
    tdble width, wi2;
    tdble x1, x2, y1, y2;
    tdble al, alfl;
    tdble zsl, zsr, zel, zer, zs, ze;
    tdble bankings, bankinge;
    // tdble dzl, dzr;
    tdble etgt, stgt;
    tdble etgtl, stgtl;
    tdble etgtr, stgtr;
    tdble stepslg = 0;
    int steps, curStep, penalty;
    const char *segtype = (const char *)NULL;
    const char *material;
    tTrackSurface *surface;
    char *segName;
    int type;
    const char *profil;
    tdble totLength;

    tdble tl, dtl, T1l, T2l;
    tdble tr, dtr, T1r, T2r;
    tdble curzel, curzer, curArc, curLength, curzsl, curzsr;
    tdble grade;

    // variable track width: the half widths at the segment's start and end (wel,
    // wer: also the previous segment's end), their change each step, and the
    // step's at its start and end
    tdble wsl, wsr, wel, wer, dwl, dwr;
    tdble hl, hr, hle, hre, sWidth, eWidth;
    tdble endInner, endOuter, along;
    tdble pel, per, cx, cy;

    void *segNameHash = NULL;

    static char path[BUFSIZE];
#define MAX_TMP_INTS 256
    int mi[MAX_TMP_INTS];
    int ind = 0;

    radius = arc = length = alf = xr = yr = newxr = newyr = xl = yl = 0;
    zel = zer = etgtl = etgtr = newxl = newyl = 0;
    type = penalty = 0;

    width = GfParmGetNum(TrackHandle, TRK_SECT_MAIN, TRK_ATT_WIDTH, (char *)NULL, 15.0);
    wi2 = (tdble)(width / 2.0);
    wsl = wsr = wel = wer = wi2;

    grade = -100000.0;
    root = (tTrackSeg *)NULL;
    totLength = 0;

    snprintf(path, sizeof(path), "%s/%s", TRK_SECT_MAIN, TRK_LST_SEGMENTS);

    if (start == NULL)
    {
        xr = xl = 0.0;
        yr = 0.0;
        yl = width;
        alf = 0.0;
        zsl = zsr = zel = zer = zs = ze = 0.0;
        stgt = etgt = 0.0;
        stgtl = etgtl = 0.0;
        stgtr = etgtr = 0.0;
    }
    else
    {
        GfParmListSeekFirst(TrackHandle, path);
        segtype = GfParmGetCurStr(TrackHandle, path, TRK_ATT_TYPE, "");
        penalty = (int)GfParmGetCurNum(TrackHandle, path, TRK_ATT_PENALTY, (char *)NULL, 0);
        GfLogDebug("~ Load segment penalty = %i\n", penalty);

        if (strcmp(segtype, TRK_VAL_STR) == 0)
        {
        }
        else if (strcmp(segtype, TRK_VAL_LFT) == 0)
        {
        }
        else if (strcmp(segtype, TRK_VAL_RGT) == 0)
        {
            xr = start->vertex[TR_SR].x;
            yr = start->vertex[TR_SR].y;
            zsl = zsr = zel = zer = zs = ze = start->vertex[TR_SR].z;
            alf = start->angle[TR_ZS];
            xl = xr - width * sin(alf);
            yl = yr + width * cos(alf);
            stgt = etgt = 0.0;
            stgtl = etgtl = 0.0;
            stgtr = etgtr = 0.0;
        }
    }

    // GfLogDebug("Track physics : kFrictionDry | Surface :\n");

    /* Main Track */
    material = GfParmGetStr(TrackHandle, TRK_SECT_MAIN, TRK_ATT_SURF, TRK_VAL_ASPHALT);
    surface = AddTrackSurface(TrackHandle, theTrack, material);
    envIndex = 0;
    DoVfactor = 1.0;
    InitSides(TrackHandle, theTrack);

    if (ext)
    {
        segNameHash = GfHashCreate(GF_HASH_TYPE_STR);
    }

    segread = 0;
    curindex = 0;
    GfParmListSeekFirst(TrackHandle, path);

    do
    {
        segtype = GfParmGetCurStr(TrackHandle, path, TRK_ATT_TYPE, NULL);
        penalty = (int)GfParmGetCurNum(TrackHandle, path, TRK_ATT_PENALTY, (char *)NULL, 0);
        GfLogDebug("~ Load segment penalty = %i\n", penalty);

        if (segtype == 0)
        {
            continue;
        }

        segread++;

        zsl = zel;
        zsr = zer;
        TSTZ(zsl);
        TSTZ(zsr);

        /* Turn Marks */
        if (ext)
        {
            char *marks = GfParmGetCurStrNC(TrackHandle, path, TRK_ATT_MARKS, NULL);
            ind = 0;

            if (marks)
            {
                marks = strdup(marks);
                char *s = strtok(marks, ";");

                while ((s != NULL) && (ind < MAX_TMP_INTS))
                {
                    mi[ind] = (int)strtol(s, NULL, 0);
                    ind++;
                    s = strtok(NULL, ";");
                }

                free(marks);
            }
        }

        /* surface change */
        material = GfParmGetCurStr(TrackHandle, path, TRK_ATT_SURF, material);
        surface = AddTrackSurface(TrackHandle, theTrack, material);
        envIndex = (int)GfParmGetCurNum(TrackHandle, path, TRK_ATT_ENVIND, (char *)NULL, (float)(envIndex + 1)) - 1;
        // TODO: is the (int) intended?
        DoVfactor = (float)((int)GfParmGetCurNum(TrackHandle, path, TRK_ATT_DOVFACTOR, (char *)NULL, 1.0));

        /* get segment type and lenght */
        if (strcmp(segtype, TRK_VAL_STR) == 0)
        {
            /* straight */
            length = GfParmGetCurNum(TrackHandle, path, TRK_ATT_LG, (char *)NULL, 0);
            type = TR_STR;
            radius = radiusend = 0;
        }
        else if (strcmp(segtype, TRK_VAL_LFT) == 0)
        {
            /* left curve */
            radius = GfParmGetCurNum(TrackHandle, path, TRK_ATT_RADIUS, (char *)NULL, 0);
            radiusend = GfParmGetCurNum(TrackHandle, path, TRK_ATT_RADIUSEND, (char *)NULL, radius);
            arc = GfParmGetCurNum(TrackHandle, path, TRK_ATT_ARC, (char *)NULL, 0);
            type = TR_LFT;
            length = (tdble)((radius + radiusend) / 2.0 * arc);
        }
        else if (strcmp(segtype, TRK_VAL_RGT) == 0)
        {
            /* right curve */
            radius = GfParmGetCurNum(TrackHandle, path, TRK_ATT_RADIUS, (char *)NULL, 0);
            radiusend = GfParmGetCurNum(TrackHandle, path, TRK_ATT_RADIUSEND, (char *)NULL, radius);
            arc = GfParmGetCurNum(TrackHandle, path, TRK_ATT_ARC, (char *)NULL, 0);
            type = TR_RGT;
            length = (tdble)((radius + radiusend) / 2.0 * arc);
        }

        segName = GfParmListGetCurEltName(TrackHandle, path);

        if (ext)
        {
            if (GfHashGetStr(segNameHash, segName))
            {
                GfLogError("DUPLICATED SEGMENT NAME \"%s\" PLEASE CHANGE IT !!!!\n", segName);
                exit(1);
            }
            GfHashAddStr(segNameHash, segName, segName);
        }

        /* variable track width: the half widths. A start that isn't set is the
           previous segment's end, an end that isn't set is the start, and the
           first segment starts at half the Main Track width. */
        pel = wel;
        per = wer;
        wsl = GfParmGetCurNum(TrackHandle, path, TRK_ATT_WSL, (char *)NULL, wel);
        wsr = GfParmGetCurNum(TrackHandle, path, TRK_ATT_WSR, (char *)NULL, wer);
        wel = GfParmGetCurNum(TrackHandle, path, TRK_ATT_WEL, (char *)NULL, wsl);
        wer = GfParmGetCurNum(TrackHandle, path, TRK_ATT_WER, (char *)NULL, wsr);
        wsl = MAX(wsl, (tdble)0);
        wsr = MAX(wsr, (tdble)0);
        wel = MAX(wel, (tdble)0);
        wer = MAX(wer, (tdble)0);

        if ((start == NULL) && (segread == 1))
        {
            /* the first segment's left edge, its start width from the right one */
            xl = xr;
            yl = yr + (wsl + wsr);
        }
        else if ((wsl != pel) || (wsr != per))
        {
            /* the width jumps where the segment starts: the center line goes on
               where it was, and the edges are the new half widths from it */
            cx = xr - per * sin(alf);
            cy = yr + per * cos(alf);
            xr = cx + wsr * sin(alf);
            yr = cy - wsr * cos(alf);
            xl = cx - wsl * sin(alf);
            yl = cy + wsl * cos(alf);
        }

        /* elevation and banking */
        zsl = GfParmGetCurNum(TrackHandle, path, TRK_ATT_ZSL, (char *)NULL, zsl);
        zsr = GfParmGetCurNum(TrackHandle, path, TRK_ATT_ZSR, (char *)NULL, zsr);
        zel = GfParmGetCurNum(TrackHandle, path, TRK_ATT_ZEL, (char *)NULL, zel);
        zer = GfParmGetCurNum(TrackHandle, path, TRK_ATT_ZER, (char *)NULL, zer);
        ze = zs = -100000.0;
        ze = GfParmGetCurNum(TrackHandle, path, TRK_ATT_ZE, (char *)NULL, ze);
        zs = GfParmGetCurNum(TrackHandle, path, TRK_ATT_ZS, (char *)NULL, zs);
        grade = GfParmGetCurNum(TrackHandle, path, TRK_ATT_GRADE, (char *)NULL, grade);

        if (zs != -100000.0)
        {
            zsr = zsl = zs;
        }
        else
        {
            zs = CenterHeight(zsl, zsr, wsl, wsr);
        }

        if (ze != -100000.0)
        {
            zer = zel = ze;
        }
        else if (grade != -100000.0)
        {
            ze = zs + length * grade;
        }
        else
        {
            ze = CenterHeight(zel, zer, wel, wer);
        }

        // banking tilts each half of the road by its own width
        bankings = atan2(zsl - zsr, wsl + wsr);
        bankinge = atan2(zel - zer, wel + wer);
        bankings = GfParmGetCurNum(TrackHandle, path, TRK_ATT_BKS, (char *)NULL, bankings);
        bankinge = GfParmGetCurNum(TrackHandle, path, TRK_ATT_BKE, (char *)NULL, bankinge);
        zsl = zs + (tdble)(tan(bankings) * wsl);
        zsr = zs - (tdble)(tan(bankings) * wsr);
        zel = ze + (tdble)(tan(bankinge) * wel);
        zer = ze - (tdble)(tan(bankinge) * wer);

        TSTZ(zsl);
        TSTZ(zsr);

        /* Get segment profil */
        profil = GfParmGetCurStr(TrackHandle, path, TRK_ATT_PROFIL, TRK_VAL_SPLINE);
        stgtl = etgtl;
        stgtr = etgtr;

        if (strcmp(profil, TRK_VAL_SPLINE) == 0)
        {
            steps = (int)GfParmGetCurNum(TrackHandle, path, TRK_ATT_PROFSTEPS, (char *)NULL, 1.0);

            if (steps == 1)
            {
                stepslg = GfParmGetCurNum(TrackHandle, path, TRK_ATT_PROFSTEPSLEN, (char *)NULL, GlobalStepLen);

                if (stepslg)
                {
                    steps = (int)(length / stepslg) + 1;
                }
                else
                {
                    steps = 1;
                }
            }

            stgtl = GfParmGetCurNum(TrackHandle, path, TRK_ATT_PROFTGTSL, (char *)NULL, stgtl);
            etgtl = GfParmGetCurNum(TrackHandle, path, TRK_ATT_PROFTGTEL, (char *)NULL, etgtl);
            stgtr = GfParmGetCurNum(TrackHandle, path, TRK_ATT_PROFTGTSR, (char *)NULL, stgtr);
            etgtr = GfParmGetCurNum(TrackHandle, path, TRK_ATT_PROFTGTER, (char *)NULL, etgtr);
            stgt = etgt = -100000.0;
            stgt = GfParmGetCurNum(TrackHandle, path, TRK_ATT_PROFTGTS, (char *)NULL, stgt);
            etgt = GfParmGetCurNum(TrackHandle, path, TRK_ATT_PROFTGTE, (char *)NULL, etgt);

            if (stgt != -100000.0)
            {
                stgtl = stgtr = stgt;
            }

            if (etgt != -100000.0)
            {
                etgtl = etgtr = etgt;
            }
        }
        else
        {
            steps = 1;
            stgtl = etgtl = (zel - zsl) / length;
            stgtr = etgtr = (zer - zsr) / length;
        }

        GfParmSetCurNum(TrackHandle, path, TRK_ATT_ID, (char *)NULL, (tdble)curindex);

        // dzl = zel - zsl; // Never used.
        // dzr = zer - zsr; // Never used.
        T1l = stgtl * length;
        T2l = etgtl * length;
        tl = 0.0;
        dtl = (tdble)(1.0 / steps);
        T1r = stgtr * length;
        T2r = etgtr * length;
        tr = 0.0;
        dtr = (tdble)(1.0 / steps);

        curStep = 0;
        curzel = zsl;
        curzer = zsr;
        curArc = arc / (tdble)steps;
        curLength = length / (tdble)steps;
        dradius = (radiusend - radius) / (tdble)steps;

        if (radiusend != radius)
        {
            /* Compute the correct curLength... */
            if (steps != 1)
            {
                dradius = (radiusend - radius) / (tdble)(steps - 1);
                tdble tmpAngle = 0;
                tdble tmpRadius = radius;

                for (curStep = 0; curStep < steps; curStep++)
                {
                    tmpAngle += curLength / tmpRadius;
                    tmpRadius += dradius;
                }

                curLength *= arc / tmpAngle;
            }
        }

        // the half widths change linearly along the segment's steps
        dwl = (wel - wsl) / (tdble)steps;
        dwr = (wer - wsr) / (tdble)steps;

        curStep = 0;

        while (curStep < steps)
        {
            hl = wsl + dwl * (tdble)curStep;
            hr = wsr + dwr * (tdble)curStep;
            hle = hl + dwl;
            hre = hr + dwr;
            sWidth = hl + hr;
            eWidth = hle + hre;

            tl += dtl;
            tr += dtr;

            curzsl = curzel;
            curzel = TrackSpline(zsl, zel, T1l, T2l, tl);

            curzsr = curzer;
            curzer = TrackSpline(zsr, zer, T1r, T2r, tr);

            if (dradius != 0)
            {
                curArc = curLength / radius;
            }

            /* allocate a new segment */
            curSeg = (tTrackSeg *)calloc(1, sizeof(tTrackSeg));

            if (root == NULL)
            {
                root = curSeg;
                curSeg->next = curSeg;
                curSeg->prev = curSeg;
            }
            else
            {
                curSeg->next = root->next;
                curSeg->next->prev = curSeg;
                curSeg->prev = root;
                root->next = curSeg;
                root = curSeg;
            }

            curSeg->type2 = TR_MAIN;
            curSeg->name = segName;
            curSeg->id = curindex;
            curSeg->penalty = penalty;
            curSeg->startWidth = sWidth;
            curSeg->endWidth = eWidth;
            curSeg->width = MIN(sWidth, eWidth);
            curSeg->surface = surface;
            curSeg->envIndex = envIndex;
            curSeg->DoVfactor = DoVfactor;
            GfLogDebug("curseg id =%d factor =%f Penalty =%i\n",curSeg->id,curSeg->DoVfactor, curSeg->penalty);
            curSeg->lgfromstart = totLength;

            if (ext && ind)
            {
                int *mrks = (int *)calloc(ind, sizeof(int));
                tSegExt *segExt = (tSegExt *)calloc(1, sizeof(tSegExt));

                memcpy(mrks, mi, ind * sizeof(int));
                segExt->nbMarks = ind;
                segExt->marks = mrks;
                curSeg->ext = segExt;
                ind = 0;
            }

            switch (type)
            {
            case TR_STR:
                /* straight */
                curSeg->type = TR_STR;
                curSeg->penalty = penalty;
                curSeg->length = curLength;
                curSeg->sin = sin(alf); // Precalculate these
                curSeg->cos = cos(alf);

                /* find end coordinates: each edge moves out by its half width's change */
                newxr = xr + curLength * cos(alf) + (hre - hr) * sin(alf);
                newyr = yr + curLength * sin(alf) - (hre - hr) * cos(alf);
                newxl = xl + curLength * cos(alf) - (hle - hl) * sin(alf);
                newyl = yl + curLength * sin(alf) + (hle - hl) * cos(alf);

                curSeg->vertex[TR_SR].x = xr;
                curSeg->vertex[TR_SR].y = yr;
                curSeg->vertex[TR_SR].z = curzsr;

                curSeg->vertex[TR_SL].x = xl;
                curSeg->vertex[TR_SL].y = yl;
                curSeg->vertex[TR_SL].z = curzsl;

                curSeg->vertex[TR_ER].x = newxr;
                curSeg->vertex[TR_ER].y = newyr;
                curSeg->vertex[TR_ER].z = curzer;

                curSeg->vertex[TR_EL].x = newxl;
                curSeg->vertex[TR_EL].y = newyl;
                curSeg->vertex[TR_EL].z = curzel;

                curSeg->angle[TR_ZS] = alf;
                curSeg->angle[TR_ZE] = alf;
                curSeg->angle[TR_YR] = atan2(curSeg->vertex[TR_ER].z - curSeg->vertex[TR_SR].z, curLength);
                curSeg->angle[TR_YL] = atan2(curSeg->vertex[TR_EL].z - curSeg->vertex[TR_SL].z, curLength);
                curSeg->angle[TR_XS] = atan2(curSeg->vertex[TR_SL].z - curSeg->vertex[TR_SR].z, sWidth);
                curSeg->angle[TR_XE] = atan2(curSeg->vertex[TR_EL].z - curSeg->vertex[TR_ER].z, eWidth);

                curSeg->Kzl = tan(curSeg->angle[TR_YR]);
                curSeg->Kzw = (curSeg->angle[TR_XE] - curSeg->angle[TR_XS]) / curLength;
                // variable track width: how fast the width changes, and how far the
                // right edge moves left (Kyi), per meter
                along = curLength;
                curSeg->Kyl = along != 0 ? (eWidth - sWidth) / along : 0;
                curSeg->Kyi = along != 0 ? (hr - hre) / along : 0;
                curSeg->rightHalf = hr;

                curSeg->rgtSideNormal.x = -sin(alf);
                curSeg->rgtSideNormal.y = cos(alf);

                TSTX(newxr);
                TSTX(newxl);
                TSTY(newyr);
                TSTY(newyl);

                break;

            case TR_LFT:
                /* left curve */
                curSeg->type = TR_LFT;
                curSeg->penalty = penalty;
                curSeg->radius = radius;
                // radius is the center line's: the edges are their half widths from it
                curSeg->radiusr = radius + hr;
                curSeg->radiusl = radius - hl;
                curSeg->arc = curArc;
                curSeg->length = curLength;
                curSeg->sin = 0.0; // Not used for curves
                curSeg->cos = 0.0;

                innerradius = radius - hl;          /* left side aligned */
                // the edges' radii at the step's end
                endInner = innerradius + (hl - hle);
                endOuter = innerradius + (hl + hre);
                cenx = xl - innerradius * sin(alf); /* compute center location: */
                ceny = yl + innerradius * cos(alf);
                curSeg->center.x = cenx;
                curSeg->center.y = ceny;

                curSeg->angle[TR_ZS] = alf;
                curSeg->angle[TR_CS] = (tdble)(alf - PI / 2.0);
                alf += curArc;
                curSeg->angle[TR_ZE] = alf;

                newxl = cenx + endInner * sin(alf); /* location of end */
                newyl = ceny - endInner * cos(alf);
                newxr = cenx + endOuter * sin(alf); /* location of end */
                newyr = ceny - endOuter * cos(alf);

                curSeg->vertex[TR_SR].x = xr;
                curSeg->vertex[TR_SR].y = yr;
                curSeg->vertex[TR_SR].z = curzsr;

                curSeg->vertex[TR_SL].x = xl;
                curSeg->vertex[TR_SL].y = yl;
                curSeg->vertex[TR_SL].z = curzsl;

                curSeg->vertex[TR_ER].x = newxr;
                curSeg->vertex[TR_ER].y = newyr;
                curSeg->vertex[TR_ER].z = curzer;

                curSeg->vertex[TR_EL].x = newxl;
                curSeg->vertex[TR_EL].y = newyl;
                curSeg->vertex[TR_EL].z = curzel;

                curSeg->angle[TR_YR] =
                    atan2(curSeg->vertex[TR_ER].z - curSeg->vertex[TR_SR].z, curArc * (innerradius + sWidth));
                curSeg->angle[TR_YL] = atan2(curSeg->vertex[TR_EL].z - curSeg->vertex[TR_SL].z, curArc * innerradius);
                curSeg->angle[TR_XS] = atan2(curSeg->vertex[TR_SL].z - curSeg->vertex[TR_SR].z, sWidth);
                curSeg->angle[TR_XE] = atan2(curSeg->vertex[TR_EL].z - curSeg->vertex[TR_ER].z, eWidth);

                curSeg->Kzl = tan(curSeg->angle[TR_YR]) * (innerradius + sWidth);
                curSeg->Kzw = (curSeg->angle[TR_XE] - curSeg->angle[TR_XS]) / curArc;
                // variable track width: per radian
                along = curArc;
                curSeg->Kyl = along != 0 ? (eWidth - sWidth) / along : 0;
                curSeg->Kyi = along != 0 ? (hr - hre) / along : 0;
                curSeg->rightHalf = hr;

                /* to find the boundary */
                al = (tdble)(curArc / 36.0);
                alfl = curSeg->angle[TR_CS];

                for (int j = 0; j < 36; j++)
                {
                    alfl += al;
                    // the edges' radii there, as they change along the step
                    tdble f = (tdble)(j + 1) / 36.0f;
                    tdble ri = innerradius + (endInner - innerradius) * f;
                    tdble ro = (innerradius + sWidth) + (endOuter - (innerradius + sWidth)) * f;
                    x1 = curSeg->center.x + (ri)*cos(alfl); /* location of end */
                    y1 = curSeg->center.y + (ri)*sin(alfl);
                    x2 = curSeg->center.x + ro * cos(alfl); /* location of end */
                    y2 = curSeg->center.y + ro * sin(alfl);
                    TSTX(x1);
                    TSTX(x2);
                    TSTY(y1);
                    TSTY(y2);
                }

                break;

            case TR_RGT:
                /* right curve */
                curSeg->type = TR_RGT;
                curSeg->penalty = penalty;
                curSeg->radius = radius;
                // radius is the center line's: the edges are their half widths from it
                curSeg->radiusr = radius - hr;
                curSeg->radiusl = radius + hl;
                curSeg->arc = curArc;
                curSeg->length = curLength;
                curSeg->sin = 0.0; // Not used for curves
                curSeg->cos = 0.0;

                innerradius = radius - hr;          /* right side aligned */
                // the edges' radii at the step's end
                endInner = innerradius + (hr - hre);
                endOuter = innerradius + (hr + hle);
                cenx = xr + innerradius * sin(alf); /* compute center location */
                ceny = yr - innerradius * cos(alf);
                curSeg->center.x = cenx;
                curSeg->center.y = ceny;

                curSeg->angle[TR_ZS] = alf;
                curSeg->angle[TR_CS] = (tdble)(alf + PI / 2.0);
                alf -= curSeg->arc;
                curSeg->angle[TR_ZE] = alf;

                newxl = cenx - endOuter * sin(alf); /* location of end */
                newyl = ceny + endOuter * cos(alf);
                newxr = cenx - endInner * sin(alf); /* location of end */
                newyr = ceny + endInner * cos(alf);

                curSeg->vertex[TR_SR].x = xr;
                curSeg->vertex[TR_SR].y = yr;
                curSeg->vertex[TR_SR].z = curzsr;

                curSeg->vertex[TR_SL].x = xl;
                curSeg->vertex[TR_SL].y = yl;
                curSeg->vertex[TR_SL].z = curzsl;

                curSeg->vertex[TR_ER].x = newxr;
                curSeg->vertex[TR_ER].y = newyr;
                curSeg->vertex[TR_ER].z = curzer;

                curSeg->vertex[TR_EL].x = newxl;
                curSeg->vertex[TR_EL].y = newyl;
                curSeg->vertex[TR_EL].z = curzel;

                curSeg->angle[TR_YR] = atan2(curSeg->vertex[TR_ER].z - curSeg->vertex[TR_SR].z, curArc * innerradius);
                curSeg->angle[TR_YL] =
                    atan2(curSeg->vertex[TR_EL].z - curSeg->vertex[TR_SL].z, curArc * (innerradius + sWidth));
                curSeg->angle[TR_XS] = atan2(curSeg->vertex[TR_SL].z - curSeg->vertex[TR_SR].z, sWidth);
                curSeg->angle[TR_XE] = atan2(curSeg->vertex[TR_EL].z - curSeg->vertex[TR_ER].z, eWidth);

                curSeg->Kzl = tan(curSeg->angle[TR_YR]) * innerradius;
                curSeg->Kzw = (curSeg->angle[TR_XE] - curSeg->angle[TR_XS]) / curArc;
                // variable track width: per radian
                along = curArc;
                curSeg->Kyl = along != 0 ? (eWidth - sWidth) / along : 0;
                curSeg->Kyi = along != 0 ? (hr - hre) / along : 0;
                curSeg->rightHalf = hr;

                /* to find the boundaries */
                al = (tdble)(curSeg->arc / 36.0);
                alfl = curSeg->angle[TR_CS];

                for (int j = 0; j < 36; j++)
                {
                    alfl -= al;
                    // the edges' radii there, as they change along the step
                    tdble f = (tdble)(j + 1) / 36.0f;
                    tdble ri = innerradius + (endInner - innerradius) * f;
                    tdble ro = (innerradius + sWidth) + (endOuter - (innerradius + sWidth)) * f;
                    x1 = curSeg->center.x + ro * cos(alfl); /* location of end */
                    y1 = curSeg->center.y + ro * sin(alfl);
                    x2 = curSeg->center.x + ri * cos(alfl); /* location of end */
                    y2 = curSeg->center.y + ri * sin(alfl);
                    TSTX(x1);
                    TSTX(x2);
                    TSTY(y1);
                    TSTY(y2);
                }

                break;
            }

            AddSides(curSeg, TrackHandle, theTrack, curStep, steps, length);

            totLength += curSeg->length;
            xr = newxr;
            yr = newyr;
            xl = newxl;
            yl = newyl;
            curindex++;
            curStep++;

            if (type != TR_STR)
            {
                /* 		GfLogDebug("radius = %f arc = %f steps %d, length %f, stepslg %f\n", radius, RAD2DEG(curArc),
                 * steps, length, curLength); */
                radius += dradius;
            }
        }

    } while (GfParmListSeekNext(TrackHandle, path) == 0);

    if (ext)
    {
        GfHashRelease(segNameHash, NULL);
    }

    /* GfLogDebug("\n"); */

    theTrack->seg = root;
    theTrack->length = totLength;
    theTrack->nseg = curindex;
}

/*
 * Curb roughness. RtTrackHeightL() ripples a rough curb along its length. Measured
 * from the start of each segment, the ripple would restart at every step of a
 * segment, and jump there; measured from the start line, a curb could start or end
 * on a bump. So it is measured along each run of curbs of the same surface, from
 * where the run starts, with the surface's wavelength adjusted so that the run
 * holds a whole number of waves: 0 at both ends, continuous in between.
 */
static bool sameCurbRun(const tTrackSeg *prev, const tTrackSeg *cur)
{
    return prev != NULL && cur != NULL && prev->style == TR_CURB && cur->style == TR_CURB &&
           prev->type2 == cur->type2 && prev->surface == cur->surface;
}

static void InitCurbRoughness(tTrack *theTrack)
{
    const int nseg = theTrack->nseg;
    tTrackSeg *first = theTrack->seg->next;

    for (int side = 0; side < 2; side++)
    {
        const tSegType2 borderType = side == TR_SIDE_RGT ? TR_RBORDER : TR_LBORDER;

        // the border of a main segment on this side, when it is a curb
        auto curbOf = [&](const tTrackSeg *mseg) -> tTrackSeg * {
            tTrackSeg *b = mseg->side[side];
            return (b != NULL && b->type2 == borderType && b->style == TR_CURB) ? b : NULL;
        };

        // start where a run starts, so that no run is split at the start line
        tTrackSeg *start = NULL;
        tTrackSeg *mseg = first;
        for (int i = 0; i < nseg; i++, mseg = mseg->next)
        {
            if (curbOf(mseg) && !sameCurbRun(curbOf(mseg->prev), curbOf(mseg)))
            {
                start = mseg;
                break;
            }
        }
        // one curb all the way round: a run of the whole lap, from the start line
        const bool wholeLap = start == NULL && curbOf(first) != NULL;
        if (wholeLap)
            start = first;
        if (start == NULL)
            continue;

        mseg = start;
        for (int i = 0; i < nseg;)
        {
            tTrackSeg *curb = curbOf(mseg);
            if (curb == NULL)
            {
                mseg = mseg->next;
                i++;
                continue;
            }

            // one run: its segments and its length
            tTrackSeg *runStart = mseg;
            tdble length = 0;
            int count = 0;
            do
            {
                length += curbOf(mseg)->length;
                mseg = mseg->next;
                count++;
            } while (i + count < nseg && sameCurbRun(curbOf(mseg->prev), curbOf(mseg)) && (!wholeLap || mseg != start));

            // a whole number of waves, at least one, as close to the surface's as can be
            const tdble k = curb->surface->kRoughWaveLen;
            tdble waves = (tdble)floor(length * k / (2.0 * PI) + 0.5);
            if (waves < 1)
                waves = 1;
            const tdble runK = length > 0 ? (tdble)(2.0 * PI * waves / length) : k;

            tdble offset = 0;
            tTrackSeg *s = runStart;
            for (int j = 0; j < count; j++, s = s->next)
            {
                tTrackSeg *c = curbOf(s);
                c->roughOffset = offset;
                c->roughWaveLen = runK;
                offset += c->length;
            }
            i += count;
        }
    }
}

/*
 * Read version 4 track segments
 */
/*
 * Gives each border step with a curb inside it (experimental) its curbSeg: a copy
 * of the step, finished, with the curb's surface, for what looks up the surface
 * under a wheel (RtTrackSurfaceSegL()), so the cars grip, sound and leave marks as
 * on the curb there.
 */
static void InitRunoffCurbs(tTrack *theTrack)
{
    tTrackSeg *mseg = theTrack->seg;
    for (int i = 0; i < theTrack->nseg; i++, mseg = mseg->next)
    {
        for (int side = 0; side < 2; side++)
        {
            tTrackSeg *b = mseg->side[side];
            if (b == NULL || (b->type2 != TR_RBORDER && b->type2 != TR_LBORDER) || b->curbSurface == NULL)
                continue;
            tTrackSeg *c = (tTrackSeg *)malloc(sizeof(tTrackSeg));
            if (c == NULL)
                GfFatal("InitRunoffCurbs: Memory allocation failed\n");
            *c = *b;
            c->surface = b->curbSurface;
            c->curbSeg = NULL;
            // owned by the border: none of the border's own
            c->barrier[0] = c->barrier[1] = NULL;
            c->ext = NULL;
            b->curbSeg = c;
        }
    }
}

void ReadTrack4(tTrack *theTrack, void *TrackHandle, tRoadCam **camList, int ext)
{
    tTrackSeg *curSeg = NULL;
    int segId;
    tRoadCam *curCam;
    tTrkLocPos trkPos;
    char *segName;

    xmin = xmax = ymin = ymax = zmin = zmax = 0.0;

    // Decide step length
    GlobalStepLen = GfParmGetNum(TrackHandle, TRK_SECT_MAIN, TRK_ATT_PROFSTEPSLEN, (char *)NULL, 0);
    // Chop all the track to uniform length sub-segments
    raisedSides.clear();
    CreateSegRing(TrackHandle, theTrack, (tTrackSeg *)NULL, (tTrackSeg *)NULL, ext);
    // no crack where a side with heights meets one without
    WeldSideCorners(theTrack);
    raisedSides.clear();
    // Where each rough curb's ripple starts, and its wavelength
    InitCurbRoughness(theTrack);
    // Check for the limits of the pit
    bool found = InitPits(theTrack, TrackHandle);
    // Add coords for drawing pit doors in modules/grscene.cpp
    AddPitDoors(theTrack, TrackHandle, found);

    /*
     * camera definitions
     */
    if (GfParmListSeekFirst(TrackHandle, TRK_SECT_CAM) == 0 && GfParmGetEltNb(TrackHandle, TRK_SECT_CAM) > 0)
    {
        do
        {
            curCam = (tRoadCam *)calloc(1, sizeof(tRoadCam));

            if (!curCam)
            {
                GfFatal("ReadTrack4: Memory allocation error");
            }

            if (*camList == NULL)
            {
                *camList = curCam;
                curCam->next = curCam;
            }
            else
            {
                curCam->next = (*camList)->next;
                (*camList)->next = curCam;
                *camList = curCam;
            }

            curCam->name = GfParmListGetCurEltName(TrackHandle, TRK_SECT_CAM);
            segName = GfParmGetCurStrNC(TrackHandle, TRK_SECT_CAM, TRK_ATT_SEGMENT, NULL);

            if (segName == 0)
            {
                GfFatal("Bad Track Definition: in Camera %s %s is missing\n", curCam->name, TRK_ATT_SEGMENT);
            }

            snprintf(path2, sizeof(path2), "%s/%s/%s", TRK_SECT_MAIN, TRK_LST_SEGMENTS, segName);
            segId = (int)GfParmGetNum(TrackHandle, path2, TRK_ATT_ID, (char *)NULL, 0);
            curSeg = theTrack->seg;

            for (int i = 0; i < theTrack->nseg; i++)
            {
                if (curSeg->id == segId)
                {
                    break;
                }

                curSeg = curSeg->next;
            }

            trkPos.seg = curSeg;
            trkPos.toRight = GfParmGetCurNum(TrackHandle, TRK_SECT_CAM, TRK_ATT_TORIGHT, (char *)NULL, 0);
            trkPos.toStart = GfParmGetCurNum(TrackHandle, TRK_SECT_CAM, TRK_ATT_TOSTART, (char *)NULL, 0);
            TrackLocal2Global(&trkPos, &(curCam->pos.x), &(curCam->pos.y));
            curCam->pos.z =
                TrackHeightL(&trkPos) + GfParmGetCurNum(TrackHandle, TRK_SECT_CAM, TRK_ATT_HEIGHT, (char *)NULL, 0);

            segName = GfParmGetCurStrNC(TrackHandle, TRK_SECT_CAM, TRK_ATT_CAM_FOV, NULL);

            if (segName == 0)
            {
                GfFatal("Bad Track Definition: in Camera %s %s is missing\n", curCam->name, TRK_ATT_CAM_FOV);
            }

            snprintf(path2, sizeof(path2), "%s/%s/%s", TRK_SECT_MAIN, TRK_LST_SEGMENTS, segName);
            segId = (int)GfParmGetNum(TrackHandle, path2, TRK_ATT_ID, (char *)NULL, 0);
            curSeg = theTrack->seg;

            for (int i = 0; i < theTrack->nseg; i++)
            {
                if (curSeg->id == segId)
                {
                    break;
                }
                curSeg = curSeg->next;
            }

            segName = GfParmGetCurStrNC(TrackHandle, TRK_SECT_CAM, TRK_ATT_CAM_FOVE, NULL);

            if (segName == 0)
            {
                GfFatal("Bad Track Definition: in Camera %s %s is missing\n", curCam->name, TRK_ATT_CAM_FOVE);
            }

            snprintf(path2, sizeof(path2), "%s/%s/%s", TRK_SECT_MAIN, TRK_LST_SEGMENTS, segName);
            segId = (int)GfParmGetNum(TrackHandle, path2, TRK_ATT_ID, (char *)NULL, 0);

            do
            {
                curSeg->cam = curCam;
                curSeg = curSeg->next;
            } while (curSeg->id != segId);
        } while (GfParmListSeekNext(TrackHandle, TRK_SECT_CAM) == 0);
    }

    /* Update the coord to be positives */
    theTrack->min.x = 0;
    theTrack->min.y = 0;
    theTrack->min.z = 0;
    theTrack->max.x = xmax - xmin;
    theTrack->max.y = ymax - ymin;
    theTrack->max.z = zmax - zmin;

    curSeg = theTrack->seg;

    for (int i = 0; i < theTrack->nseg; i++)
    { /* read the segment data: */
        if ((curSeg->lgfromstart + curSeg->length) > (theTrack->length - 50.0))
        {
            curSeg->raceInfo |= TR_LAST;
        }
        else if (curSeg->lgfromstart < 50.0)
        {
            curSeg->raceInfo |= TR_START;
        }
        else
        {
            curSeg->raceInfo |= TR_NORMAL;
        }

        normSeg(curSeg);

        if (curSeg->lside)
        {
            normSeg(curSeg->lside);
            if (curSeg->lside->lside)
            {
                normSeg(curSeg->lside->lside);
            }
        }

        if (curSeg->rside)
        {
            normSeg(curSeg->rside);

            if (curSeg->rside->rside)
            {
                normSeg(curSeg->rside->rside);
            }
        }

        curSeg = curSeg->next;
    }

    if (*camList != NULL)
    {
        curCam = *camList;

        do
        {
            curCam = curCam->next;
            curCam->pos.x -= xmin;
            curCam->pos.y -= ymin;
            curCam->pos.z -= zmin;
        } while (curCam != *camList);
    }

    // the curbs inside plan borders as copies of their borders, now that the
    // borders are finished and in place
    InitRunoffCurbs(theTrack);
}
