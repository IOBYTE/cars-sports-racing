/***************************************************************************
                      rttrack.cpp -- Track utilities functions
                             -------------------
    created              : Sat Aug 14 23:03:22 CEST 1999
    copyright            : (C) 1999 by Eric Espie
    email                : torcs@free.fr
    version              : $Id: rttrack.cpp 8386 2022-08-09 20:11:04Z iobyte $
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
            This is a collection of useful functions for programming a robot.
    @author	<a href=mailto:torcs@free.fr>Eric Espie</a>
    @version	$Id: rttrack.cpp 8386 2022-08-09 20:11:04Z iobyte $
    @ingroup	robottools
*/

/** @defgroup tracktools	Track related tools for robots.
    All the accesses to the track structure, car position...
    @ingroup	robottools
*/

#include <cstdlib>
#include <math.h>
#ifdef WIN32
#include <windows.h>
#endif
#include <car.h>
#include <tgf.h>
#include <track.h>

#include "robottools.h"

/** Get the track width at the specified point.
    @ingroup	tracktools
    @param	seg	Segment
    @param	toStart	Distance from the beginning of the segment.
            <br>The units are:
        - meters for straights
        - radians for turns
    @return	Width of the track at this point.
    @note	The Pit lane and the track have different width, and the side segments have variable width.
 */
tdble RtTrackGetWidth(tTrackSeg *seg, tdble toStart)
{
    return fabs(seg->startWidth + toStart * seg->Kyl);
}

/* The width of seg at toStart for finding where a point is across the track: the
   main track's width there (it changes along a segment of a variable-width track,
   version 4), and a border's or side's width (the narrowest) as before. */
static tdble widthAcross(tTrackSeg *seg, tdble toStart)
{
    if (seg->type2 == TR_MAIN)
        return RtTrackGetWidth(seg, toStart);

    return seg->width;
}

/** Get the height of a border (curb or wall) at a distance from its start
    @ingroup	tracktools
    @param	seg	Border segment
    @param	toStart	Distance from the beginning of the segment.
            <br>The units are:
        - meters for straights
        - radians for turns
    @return	Height of the border at this point: it changes along the segment
            from startHeight to endHeight when they differ (version 4 tracks),
            otherwise it is height.
 */
tdble RtTrackGetBorderHeight(tTrackSeg *seg, tdble toStart)
{
    if (seg->startHeight != seg->endHeight)
        return seg->startHeight + toStart * seg->Kyh;

    return seg->height;
}

/** Convert a Local position (segment, toRight, toStart)
    @ingroup	tracktools
    into a Global one (X, Y)
    The ToStart position refers to the current segment,
    the function will not search for next segment if toStart
    is greater than the segment length.
    toStart represent an angle in radian for curves
    and a length in meters for straights.
    @param	p	Local position
    @param	X	returned X position
    @param	Y	returned Y position
    @param	flag	Local position use:
            - TR_TOMIDDLE the toMiddle field is used
            - TR_TORIGHT the toRight field is used
            - TR_TOLEFT the toLeft field is used
*/
void RtTrackLocal2Global(tTrkLocPos *p, tdble *X, tdble *Y, int flag)
{
    tdble r, a;
    tdble tr;

    tTrackSeg *seg = p->seg;

    // A border or side: from its right edge, which TR_TORIGHT places where it is
    // along the segment, with its width there. Its edges can drift and its width
    // can change (tapered borders and sides, variable track width), and its radii
    // on a curve are its inner edge's and its widest extent's, not its edges'.
    if ((flag == TR_TOLEFT || flag == TR_TOMIDDLE) &&
        (seg->type2 == TR_LSIDE || seg->type2 == TR_RSIDE || seg->type2 == TR_LBORDER || seg->type2 == TR_RBORDER))
    {
        tTrkLocPos q = *p;
        const tdble width = RtTrackGetWidth(seg, p->toStart);

        q.toRight = flag == TR_TOLEFT ? width - p->toLeft : p->toMiddle + width / 2.0f;
        RtTrackLocal2Global(&q, X, Y, TR_TORIGHT);
        return;
    }

    switch (flag)
    {
    case TR_TOMIDDLE:
        switch (seg->type)
        {
        // The middle is halfway between the edges where the point is. On the main
        // track of a variable-width track (version 4) the width changes along the
        // segment and the right edge drifts by Kyi, and the halves can differ, so
        // the middle isn't the center line the curve's radius is for.
        case TR_STR:
            /* Jussi Pajala: must be divided by two to get middle of the track ! */
            if (seg->type2 == TR_MAIN)
                tr = p->toMiddle + RtTrackGetWidth(seg, p->toStart) / 2.0f + seg->Kyi * p->toStart;
            else
                tr = p->toMiddle + seg->startWidth / 2.0f;
            *X = seg->vertex[TR_SR].x + p->toStart * seg->cos - tr * seg->sin;
            *Y = seg->vertex[TR_SR].y + p->toStart * seg->sin + tr * seg->cos;
            break;

        case TR_LFT:
            a = seg->angle[TR_ZS] + p->toStart;
            if (seg->type2 == TR_MAIN)
                r = seg->radiusr - seg->Kyi * p->toStart - RtTrackGetWidth(seg, p->toStart) / 2.0f - p->toMiddle;
            else
                r = seg->radius - p->toMiddle;
            *X = seg->center.x + r * sin(a);
            *Y = seg->center.y - r * cos(a);
            break;

        case TR_RGT:
            a = seg->angle[TR_ZS] - p->toStart;
            if (seg->type2 == TR_MAIN)
                r = seg->radiusr + seg->Kyi * p->toStart + RtTrackGetWidth(seg, p->toStart) / 2.0f + p->toMiddle;
            else
                r = seg->radius + p->toMiddle;
            *X = seg->center.x - r * sin(a);
            *Y = seg->center.y + r * cos(a);
            break;
        }
        break;

    case TR_TORIGHT:
        switch (seg->type)
        {
        case TR_STR:
            switch (seg->type2)
            {
            case TR_MAIN:
            case TR_LSIDE:
            case TR_LBORDER:
                // vertex[TR_SR] is the inner edge; it drifts by Kyi (0 except
                // for a side outside a tapered border)
                tr = p->toRight + seg->Kyi * p->toStart;
                break;
            case TR_RSIDE:
            case TR_RBORDER:
                // vertex[TR_SR] is the outer edge; it drifts by Kyi + Kyl
                tr = p->toRight - (seg->Kyl + seg->Kyi) * p->toStart;
                break;
            default:
                tr = 0;
                break;
            }
            *X = seg->vertex[TR_SR].x + p->toStart * seg->cos - tr * seg->sin;
            *Y = seg->vertex[TR_SR].y + p->toStart * seg->sin + tr * seg->cos;
            break;

        case TR_LFT:
            a = seg->angle[TR_ZS] + p->toStart;
            switch (seg->type2)
            {
            case TR_MAIN:
            case TR_LSIDE:
            case TR_LBORDER:
                r = seg->radiusr - seg->Kyi * p->toStart - p->toRight;
                break;
            case TR_RSIDE:
            case TR_RBORDER:
                r = seg->radiusl + seg->Kyi * p->toStart + seg->startWidth + seg->Kyl * p->toStart - p->toRight;
                break;
            default:
                r = 0;
                break;
            }
            *X = seg->center.x + r * sin(a);
            *Y = seg->center.y - r * cos(a);
            break;

        case TR_RGT:
            a = seg->angle[TR_ZS] - p->toStart;
            switch (seg->type2)
            {
            case TR_MAIN:
            case TR_LSIDE:
            case TR_LBORDER:
                r = seg->radiusr + seg->Kyi * p->toStart + p->toRight;
                break;
            case TR_RSIDE:
            case TR_RBORDER:
                r = seg->radiusl - seg->Kyi * p->toStart - seg->startWidth - seg->Kyl * p->toStart + p->toRight;
                break;
            default:
                r = 0;
                break;
            }
            *X = seg->center.x - r * sin(a);
            *Y = seg->center.y + r * cos(a);
            break;
        }
        break;

    case TR_TOLEFT:
        switch (seg->type)
        {
        // On the main track the left edge drifts by Kyl + Kyi (variable track
        // width, version 4; 0 otherwise): its width changes and its right edge drifts.
        case TR_STR:
            tr = seg->startWidth + seg->Kyl * p->toStart - p->toLeft;
            if (seg->type2 == TR_MAIN)
                tr += seg->Kyi * p->toStart;
            *X = seg->vertex[TR_SR].x + p->toStart * seg->cos - tr * seg->sin;
            *Y = seg->vertex[TR_SR].y + p->toStart * seg->sin + tr * seg->cos;
            break;

        case TR_LFT:
            a = seg->angle[TR_ZS] + p->toStart;
            if (seg->type2 == TR_MAIN)
                r = seg->radiusl - (seg->Kyl + seg->Kyi) * p->toStart + p->toLeft;
            else
                r = seg->radiusl + p->toLeft;
            *X = seg->center.x + r * sin(a);
            *Y = seg->center.y - r * cos(a);
            break;

        case TR_RGT:
            a = seg->angle[TR_ZS] - p->toStart;
            r = seg->radiusr + seg->startWidth + seg->Kyl * p->toStart - p->toLeft;
            if (seg->type2 == TR_MAIN)
                r += seg->Kyi * p->toStart;
            *X = seg->center.x - r * sin(a);
            *Y = seg->center.y + r * cos(a);
            break;
        }
        break;
    }
}

/** Convert a Global (segment, X, Y) position into a Local one (segment, toRight, toStart)
    @ingroup	tracktools
    The segment in the Global position is used to start the search of a good segment
    in term of toStart value.
    The segments are scanned in order to find a toStart value between 0 and the length
    of the segment for straights or the arc of the curve.
    The sides parameters is to indicate wether to use the track sides (1) or not (0) in
    the toRight computation.
    @param	segment	Current segment
    @param	X	Current X position
    @param	Y	Current Y position
    @param	p	Returned local position
    @param	type	Type of local position desired:
                - TR_LPOS_MAIN relative to the main segment
            - TR_LPOS_SEGMENT if the point is on a side, relative to this side
            - TR_LPOS_TRACK local pos includes all the track width
 */

void RtTrackGlobal2Local(tTrackSeg *segment, tdble X, tdble Y, tTrkLocPos *p, int type)
{
    int segnotfound = 1;
    tdble x, y;
    tTrackSeg *seg = segment;
    tTrackSeg *sseg;
    tdble theta, a2;
    int depl = 0;
    tdble curWidth;

    p->type = type;

    while (segnotfound)
    {

        switch (seg->type)
        {
        case TR_STR:
            /* rotation */
            tdble ts;

            x = X - seg->vertex[TR_SR].x;
            y = Y - seg->vertex[TR_SR].y;
            ts = x * seg->cos + y * seg->sin;
            p->seg = seg;
            p->toStart = ts;
            p->toRight = y * seg->cos - x * seg->sin;
            if ((ts < 0) && (depl < 1))
            {
                /* get back */
                seg = seg->prev;
                depl = -1;
            }
            else if ((ts > seg->length) && (depl > -1))
            {
                seg = seg->next;
                depl = 1;
            }
            else
            {
                segnotfound = 0;
            }
            break;

        case TR_LFT:
            /* rectangular to polar */
            x = X - seg->center.x;
            y = Y - seg->center.y;
            a2 = seg->arc / 2.0f;
            theta = atan2(y, x) - (seg->angle[TR_CS] + a2);
            FLOAT_NORM_PI_PI(theta);
            p->seg = seg;
            p->toStart = theta + a2;
            p->toRight = seg->radiusr - sqrt(x * x + y * y);
            if ((theta < -a2) && (depl < 1))
            {
                seg = seg->prev;
                depl = -1;
            }
            else if ((theta > a2) && (depl > -1))
            {
                seg = seg->next;
                depl = 1;
            }
            else
            {
                segnotfound = 0;
            }
            break;

        case TR_RGT:
            /* rectangular to polar */

            x = X - seg->center.x;
            y = Y - seg->center.y;
            a2 = seg->arc / 2.0f;
            theta = seg->angle[TR_CS] - a2 - atan2(y, x);
            FLOAT_NORM_PI_PI(theta);
            p->seg = seg;
            p->toStart = theta + a2;
            p->toRight = sqrt(x * x + y * y) - seg->radiusr;
            if ((theta < -a2) && (depl < 1))
            {
                seg = seg->prev;
                depl = -1;
            }
            else if ((theta > a2) && (depl > -1))
            {
                seg = seg->next;
                depl = 1;
            }
            else
            {
                segnotfound = 0;
            }
            break;
        }
    }

    /* The main track's width can change along a segment (variable track width,
       version 4): its right edge drifts by Kyi, and toRight is from where it is.
       The middle is halfway between the edges there. */
    if (seg->type2 == TR_MAIN)
    {
        p->toRight -= seg->Kyi * p->toStart;
    }
    const tdble mainWidth = widthAcross(seg, p->toStart);
    p->toMiddle = p->toRight - mainWidth / 2.0f;
    p->toLeft = mainWidth - p->toRight;

    /* Consider all the track with the sides */
    /* Stay on main segment */
    if (type == TR_LPOS_TRACK)
    {
        if (seg->rside != NULL)
        {
            sseg = seg->rside;
            p->toRight += RtTrackGetWidth(sseg, p->toStart);
            sseg = sseg->rside;
            if (sseg)
            {
                p->toRight += RtTrackGetWidth(sseg, p->toStart);
            }
        }
        if (seg->lside != NULL)
        {
            sseg = seg->lside;
            p->toLeft += RtTrackGetWidth(sseg, p->toStart);
            sseg = sseg->lside;
            if (sseg)
            {
                p->toLeft += RtTrackGetWidth(sseg, p->toStart);
            }
        }
    }

    /* Relative to a segment, change to the side segment if necessary */
    if (type == TR_LPOS_SEGMENT)
    {
        if ((p->toRight < 0) && (seg->rside != NULL))
        {
            sseg = seg->rside;
            p->seg = sseg;
            curWidth = RtTrackGetWidth(sseg, p->toStart);
            p->toRight += curWidth;
            p->toLeft -= mainWidth;
            p->toMiddle += (mainWidth + curWidth) / 2.0f;
            if ((p->toRight < 0) && (sseg->rside != NULL))
            {
                p->toLeft -= curWidth;
                p->toMiddle += curWidth / 2.0f;
                seg = sseg;
                sseg = seg->rside;
                curWidth = RtTrackGetWidth(sseg, p->toStart);
                p->seg = sseg;
                p->toRight += curWidth;
                p->toMiddle += curWidth / 2.0f;
            }
        }
        else if ((p->toLeft < 0) && (seg->lside != NULL))
        {
            sseg = seg->lside;
            p->seg = sseg;
            curWidth = RtTrackGetWidth(sseg, p->toStart);
            p->toRight += -mainWidth;
            p->toMiddle -= (mainWidth + curWidth) / 2.0f;
            p->toLeft += curWidth;
            if ((p->toLeft < 0) && (sseg->lside != NULL))
            {
                p->toRight -= curWidth;
                p->toMiddle -= curWidth / 2.0f;
                seg = sseg;
                sseg = seg->lside;
                curWidth = RtTrackGetWidth(sseg, p->toStart);
                p->seg = sseg;
                p->toMiddle -= curWidth / 2.0f;
                p->toLeft += curWidth;
            }
        }
    }
}

/* The ripple of a rough curb lg meters along the segment, -1 to 1: along its run
   of curbs of the same surface when the track loader set it (see roughOffset),
   from the start of the segment otherwise */
static tdble curbRipple(const tTrackSeg *seg, tdble lg)
{
    if (seg->roughWaveLen > 0)
        return sin(seg->roughWaveLen * (seg->roughOffset + lg));

    return sin(seg->surface->kRoughWaveLen * lg);
}

/** Returns the absolute height in meters of the road
    at the Local position p.
    If the point lies outside the track (and sides)
    the height is computed using the tangent to the banking
    of the segment (or side).
    @verbatim
|                + Point given
|               .^
|              . |
|             .  |
|            .   |
|           /    | heigth
|          /     |
|   ______/      v
|   ^    ^^  ^
|   |    ||  |
|    track side
    @endverbatim
    @ingroup	tracktools
    @param	p	Local position
    @return	Height in meters
 */
/* The segment (main, border or side) a Local position lies on, and how far it is
   from that segment's right edge (tr), as RtTrackHeightL() finds them */
static tTrackSeg *segAcross(tTrkLocPos *p, tdble *trOut)
{
    tdble tr = p->toRight;
    tTrackSeg *seg = p->seg;
    if ((tr < 0) && (seg->rside != NULL))
    {
        seg = seg->rside;
        tr += RtTrackGetWidth(seg, p->toStart);

        if ((tr < 0) && (seg->rside != NULL))
        {
            seg = seg->rside;
            tr += RtTrackGetWidth(seg, p->toStart);
        }
    }
    else if ((tr > widthAcross(seg, p->toStart)) && (seg->lside != NULL))
    {
        tr -= widthAcross(seg, p->toStart);
        seg = seg->lside;
        if ((tr > RtTrackGetWidth(seg, p->toStart)) && (seg->lside != NULL))
        {
            tr -= RtTrackGetWidth(seg, p->toStart);
            seg = seg->lside;
        }
    }
    *trOut = tr;
    return seg;
}

/* A curb inside a plan border (experimental, TRK_ATT_CURBSWIDTH), at its inner
   edge next to the road, toStart along the border seg: whether the point tr from
   the border's right edge is on it, and where it is across the border (trRoad at
   the road's edge, trOuter at its outer edge), its width and its height there */
static bool runoffCurbAt(const tTrackSeg *seg, tdble toStart, tdble tr, tdble *trRoad, tdble *trOuter, tdble *h)
{
    if (seg->style != TR_PLAN || seg->curbSurface == NULL || (seg->curbStartWidth <= 0 && seg->curbEndWidth <= 0))
        return false;
    if (seg->type2 != TR_RBORDER && seg->type2 != TR_LBORDER)
        return false;

    const tdble end = seg->type == TR_STR ? seg->length : seg->arc;
    const tdble t = end > 0 ? toStart / end : 0;
    const tdble w = RtTrackGetWidth((tTrackSeg *)seg, toStart);
    const tdble cw = MIN(w, seg->curbStartWidth + (seg->curbEndWidth - seg->curbStartWidth) * t);
    if (cw < 0.001f)
        return false;

    // the road is at the border's left edge on the right side, at its right edge
    // on the left side
    const bool right = seg->type2 == TR_RBORDER;
    *trRoad = right ? w : 0;
    *trOuter = right ? w - cw : cw;
    *h = seg->curbStartHeight + (seg->curbEndHeight - seg->curbStartHeight) * t;
    return tr >= MIN(*trRoad, *trOuter) && tr <= MAX(*trRoad, *trOuter);
}

/* How far a point toStart along a border is from the starting line, along the
   middle of the track: from its main segment, so it carries on from one border
   step to the next (each step's own toStart starts again at 0) */
static tdble alongTrack(const tTrackSeg *seg, tdble toStart)
{
    const tTrackSeg *m = seg->type2 == TR_RBORDER ? seg->lside : seg->rside;
    if (m == NULL || m->type2 != TR_MAIN)
        return seg->type == TR_STR ? toStart : toStart * seg->radius;
    return m->lgfromstart + (m->type == TR_STR ? toStart : toStart * m->radius);
}

/* How high a curb inside a plan border lifts the border tr from its right edge,
   toStart along it: its top rises in a straight line from the road's edge to its
   height at its outer edge, where it drops to the run-off, as trackgen builds it,
   and its surface's roughness ripples along it, continuously from one step to the
   next. 0 off the curb, and on a border without one. */
static tdble runoffCurbHeight(const tTrackSeg *seg, tdble toStart, tdble tr)
{
    tdble trRoad, trOuter, h;
    if (!runoffCurbAt(seg, toStart, tr, &trRoad, &trOuter, &h))
        return 0;

    const tdble frac = fabs(tr - trRoad) / fabs(trOuter - trRoad);
    const tTrackSurface *s = seg->curbSurface;
    return frac * (h + s->kRoughness * sin(s->kRoughWaveLen * alongTrack(seg, toStart)));
}

/** Returns how high a curb inside a plan border (experimental) lifts the track at
    the Local position p, which RtTrackHeightL() includes: 0 off such a curb.
    trackgen builds the run-off under it without it.
    @ingroup	tracktools
    @param	p	Local position
    @return	Height in meters
 */
tdble RtTrackRunoffCurbHeightL(tTrkLocPos *p)
{
    tdble tr;
    tTrackSeg *seg = segAcross(p, &tr);
    return runoffCurbHeight(seg, p->toStart, tr);
}

/** Returns the segment whose surface is under the Local position p: the segment
    it lies on, or, on a curb inside a plan border (experimental), the border as
    the curb is (the same segment with the curb's surface, see curbSeg).
    @ingroup	tracktools
    @param	p	Local position
    @return	Segment
 */
tTrackSeg *RtTrackSurfaceSegL(tTrkLocPos *p)
{
    tdble tr, trRoad, trOuter, h;
    tTrackSeg *seg = segAcross(p, &tr);
    if (seg->curbSeg != NULL && runoffCurbAt(seg, p->toStart, tr, &trRoad, &trOuter, &h))
        return seg->curbSeg;
    return seg;
}

tdble RtTrackHeightL(tTrkLocPos *p)
{
    tdble lg;
    tdble tr = p->toRight;
    tTrackSeg *seg = p->seg;
    // bool left_side = true; // Never used.
    if ((tr < 0) && (seg->rside != NULL))
    {
        //    left_side = false; // Never used.

        seg = seg->rside;
        tr += RtTrackGetWidth(seg, p->toStart);

        if ((tr < 0) && (seg->rside != NULL))
        {
            seg = seg->rside;
            tr += RtTrackGetWidth(seg, p->toStart);
        }
    }
    else if ((tr > widthAcross(seg, p->toStart)) && (seg->lside != NULL))
    {
        tr -= widthAcross(seg, p->toStart);
        seg = seg->lside;
        if ((tr > RtTrackGetWidth(seg, p->toStart)) && (seg->lside != NULL))
        {
            tr -= RtTrackGetWidth(seg, p->toStart);
            seg = seg->lside;
        }
    }

    switch (seg->type)
    {
    case TR_STR:
        lg = p->toStart;
        break;
    default:
        lg = p->toStart * seg->radius;
        break;
    }
    if (seg->style == TR_CURB)
    {
        // Curbs may be tapered: use the width at this point, not seg->width (the minimum).
        const tdble w = RtTrackGetWidth(seg, p->toStart);
        if (w < 0.001f)
        {
            // Curb tapers to nothing here: plain surface height.
            return seg->vertex[TR_SR].z + p->toStart * seg->Kzl + tr * tan(seg->angle[TR_XS] + p->toStart * seg->Kzw);
        }

        // Cross slope of the curb: its height here over its width here. A curb
        // whose start and end heights differ changes height along the segment;
        // one whose segment sets "height" and whose widths differ is given
        // heights in proportion to its widths when the track is loaded, so it
        // keeps the slope of its wide end and its outer edge goes down to the ground
        // where it narrows to zero (trackgen draws it the same way). Constant
        // width curbs rise by about seg->height across their width.
        const tdble slope = atan2(RtTrackGetBorderHeight(seg, p->toStart), w);

        // The final height = starting height + height difference due
        // to track angle + height difference due to curb (this seems
        // to be the way it is implemented in the graphics too: the
        // curb does not adding an angle to the main track, but a
        // height in global coords).
        if (seg->type2 == TR_RBORDER)
        {
            // alpha shows how far we've moved into this segment.
            tdble alpha = w - tr;
            tdble angle = seg->angle[TR_XS] + p->toStart * seg->Kzw;
            tdble noise = seg->surface->kRoughness * curbRipple(seg, lg) * alpha / w;
            tdble start_height = seg->vertex[TR_SR].z + p->toStart * seg->Kzl;
            return start_height + tr * tan(angle) + alpha * slope + noise;
        }

        return seg->vertex[TR_SR].z + p->toStart * seg->Kzl +
               tr * (tan(seg->angle[TR_XS] + p->toStart * seg->Kzw) + slope) +
               seg->surface->kRoughness * curbRipple(seg, lg) * tr / w;
    }

    // a curb inside a plan border (experimental): the run-off's plane, lifted by
    // the curb, which has its own roughness instead of the run-off's
    const tdble curb = runoffCurbHeight(seg, p->toStart, tr);
    if (curb != 0)
        return seg->vertex[TR_SR].z + p->toStart * seg->Kzl + tr * tan(seg->angle[TR_XS] + p->toStart * seg->Kzw) + curb;

    return seg->vertex[TR_SR].z + p->toStart * seg->Kzl + tr * tan(seg->angle[TR_XS] + p->toStart * seg->Kzw) +
           seg->surface->kRoughness * sin(seg->surface->kRoughWaveLen * tr) * sin(seg->surface->kRoughWaveLen * lg);
}

/* get the real segment */
tTrackSeg *RtTrackGetSeg(tTrkLocPos *p)
{
    tdble tr = p->toRight;
    tTrackSeg *seg = p->seg;

    if ((tr < 0) && (seg->rside != NULL))
    {
        seg = seg->rside;
        tr += RtTrackGetWidth(seg, p->toStart);
        if ((tr < 0) && (seg->rside != NULL))
        {
            seg = seg->rside;
            tr += RtTrackGetWidth(seg, p->toStart);
        }
    }
    else if ((tr > widthAcross(seg, p->toStart)) && (seg->lside != NULL))
    {
        tr -= widthAcross(seg, p->toStart);
        seg = seg->lside;
        if ((tr > RtTrackGetWidth(seg, p->toStart)) && (seg->lside != NULL))
        {
            tr -= RtTrackGetWidth(seg, p->toStart);
            seg = seg->lside;
        }
    }
    return seg;
}

/** Returns the absolute height in meters of the road
    at the Global position (segment, X, Y)
    @ingroup	tracktools
    @param	seg	Segment
    @param	X	Global X position
    @param	Y	Global Y position
    @return	Height in meters
 */
tdble RtTrackHeightG(tTrackSeg *seg, tdble X, tdble Y)
{
    tTrkLocPos p;

    RtTrackGlobal2Local(seg, X, Y, &p, TR_LPOS_SEGMENT);
    return RtTrackHeightL(&p);
}

/** Give the normal vector of the border of the track
    including the sides.
    The side parameter is used to indicate the right (TR_RGT)
    of the left (TR_LFT) side to consider.
    The Global position given (segment, X, Y) is used
    to project the point on the border, it is not necessary
    to give a point directly on the border itself.
    The vector is normalized.
    @ingroup	tracktools
    @param	seg	Current segment
    @param	X	Global X position
    @param	Y	Global Y position
    @param	side	Side where the normal is wanted
            - TR_LFT for left side
            - TR_RGT for right side
    @param	norm	Returned normalized side normal vector
    @todo	RtTrackSideNormalG: Give the correct normal for variable width sides.
 */
void RtTrackSideNormalG(tTrackSeg *seg, tdble X, tdble Y, int side, t3Dd *norm)
{
    tdble lg;

    switch (seg->type)
    {
    case TR_STR:
        if (side == TR_RGT)
        {
            norm->x = seg->rgtSideNormal.x;
            norm->y = seg->rgtSideNormal.y;
        }
        else
        {
            norm->x = -seg->rgtSideNormal.x;
            norm->y = -seg->rgtSideNormal.y;
        }
        break;
    case TR_RGT:
        if (side == TR_LFT)
        {
            norm->x = seg->center.x - X;
            norm->y = seg->center.y - Y;
        }
        else
        {
            norm->x = X - seg->center.x;
            norm->y = Y - seg->center.y;
        }
        lg = 1.0f / sqrt(norm->x * norm->x + norm->y * norm->y);
        norm->x *= lg;
        norm->y *= lg;
        break;
    case TR_LFT:
        if (side == TR_RGT)
        {
            norm->x = seg->center.x - X;
            norm->y = seg->center.y - Y;
        }
        else
        {
            norm->x = X - seg->center.x;
            norm->y = Y - seg->center.y;
        }
        lg = 1.0f / sqrt(norm->x * norm->x + norm->y * norm->y);
        norm->x *= lg;
        norm->y *= lg;
        break;
    }
}

/** Used to get the tangent angle for a track position
    The angle is given in radian.
    the angle 0 is parallel to the first segment start.
    @ingroup	tracktools
    @param	p	Local position
    @return	Tagent angle in radian.
    @note	For side segment, the track side is used for the tangent.
 */

tdble RtTrackSideTgAngleL(tTrkLocPos *p)
{
    switch (p->seg->type)
    {
    case TR_STR:
        return p->seg->angle[TR_ZS];
        break;
    case TR_RGT:
        return p->seg->angle[TR_ZS] - p->toStart;
        break;
    case TR_LFT:
        return p->seg->angle[TR_ZS] + p->toStart;
        break;
    }
    return 0;
}

/** Used to get the normal vector of the road (pointing upward).
    Local coordinates are used to locate the point where to
    get the road normal vector.
    The vector is normalized.
    @ingroup	tracktools
    @param	p	Local position
    @param	norm	Returned normalized road normal vector
 */
void RtTrackSurfaceNormalL(tTrkLocPos *p, t3Dd *norm)
{
    tTrkLocPos p1;
    t3Dd px1, px2, py1, py2;
    t3Dd v1, v2;
    tdble lg;

    p1.seg = p->seg;

    p1.toStart = 0;
    p1.toRight = p->toRight;
    RtTrackLocal2Global(&p1, &px1.x, &px1.y, TR_TORIGHT);
    px1.z = RtTrackHeightL(&p1);

    if (p1.seg->type == TR_STR)
    {
        p1.toStart = p1.seg->length;
    }
    else
    {
        p1.toStart = p1.seg->arc;
    }
    RtTrackLocal2Global(&p1, &px2.x, &px2.y, TR_TORIGHT);
    px2.z = RtTrackHeightL(&p1);

    p1.toRight = 0;
    p1.toStart = p->toStart;
    RtTrackLocal2Global(&p1, &py1.x, &py1.y, TR_TORIGHT);
    py1.z = RtTrackHeightL(&p1);

    p1.toRight = widthAcross(p1.seg, p1.toStart);
    RtTrackLocal2Global(&p1, &py2.x, &py2.y, TR_TORIGHT);
    py2.z = RtTrackHeightL(&p1);

    // a plan border with a curb inside it (experimental): the four points above
    // are on the run-off's plane, not lifted by the curb where one of them falls
    // on it (its width changes along the border), and on the curb the slope across
    // is its top's, from its right edge to its left edge, so the car feels it
    if (p->seg->curbSurface != NULL && p->seg->style == TR_PLAN)
    {
        p1.toStart = 0;
        p1.toRight = p->toRight;
        px1.z -= RtTrackRunoffCurbHeightL(&p1);
        p1.toStart = p->seg->type == TR_STR ? p->seg->length : p->seg->arc;
        px2.z -= RtTrackRunoffCurbHeightL(&p1);
        p1.toStart = p->toStart;
        p1.toRight = 0;
        py1.z -= RtTrackRunoffCurbHeightL(&p1);
        p1.toRight = widthAcross(p1.seg, p1.toStart);
        py2.z -= RtTrackRunoffCurbHeightL(&p1);

        tdble tr, trRoad, trOuter, h;
        if (segAcross(p, &tr) == p->seg && runoffCurbAt(p->seg, p->toStart, tr, &trRoad, &trOuter, &h))
        {
            p1.toRight = MIN(trRoad, trOuter);
            RtTrackLocal2Global(&p1, &py1.x, &py1.y, TR_TORIGHT);
            py1.z = RtTrackHeightL(&p1) - RtTrackRunoffCurbHeightL(&p1) + (p1.toRight == trOuter ? h : 0);
            p1.toRight = MAX(trRoad, trOuter);
            RtTrackLocal2Global(&p1, &py2.x, &py2.y, TR_TORIGHT);
            py2.z = RtTrackHeightL(&p1) - RtTrackRunoffCurbHeightL(&p1) + (p1.toRight == trOuter ? h : 0);
        }
    }

    v1.x = px2.x - px1.x;
    v1.y = px2.y - px1.y;
    v1.z = px2.z - px1.z;
    v2.x = py2.x - py1.x;
    v2.y = py2.y - py1.y;
    v2.z = py2.z - py1.z;

    norm->x = v1.y * v2.z - v2.y * v1.z;
    norm->y = v2.x * v1.z - v1.x * v2.z;
    norm->z = v1.x * v2.y - v2.x * v1.y;
    lg = sqrt(norm->x * norm->x + norm->y * norm->y + norm->z * norm->z);
    if (lg == 0.0)
    {
        lg = 1.0f;
    }
    else
    {
        lg = 1.0f / lg;
    }
    norm->x *= lg;
    norm->y *= lg;
    norm->z *= lg;
}

/** Get the distance from the start lane.
    @ingroup	tracktools
    @param	car 	the concerned car.
    @return	The distance between the start lane and the car.
 */
tdble RtGetDistFromStart(tCarElt *car)
{
    tTrkLocPos *p = &(car->_trkPos);
    return RtGetDistFromStart2(p);
}

/** Get the distance from the start lane.
    @ingroup	tracktools
    @param	p	Local position
    @return	The distance between the start lane and the car.
 */
tdble RtGetDistFromStart2(tTrkLocPos *p)
{
    tTrackSeg *seg;
    tdble lg;

    seg = p->seg;
    lg = seg->lgfromstart;

    switch (seg->type)
    {
    case TR_STR:
        lg += p->toStart;
        break;
    default:
        lg += p->toStart * seg->radius;
        break;
    }
    return lg;
}

/** Get the distance to the pit stop.
    @ingroup	tracktools
    @param	car 	The concerned car.
    @param	track	The current Track
    @param	dL	Length to the pits
    @param	dW	Width to the pits
    @return	0
    @note	dW > 0 if the pit is on the right
*/
int RtDistToPit(struct CarElt *car, tTrack *track, tdble *dL, tdble *dW)
{
    tTrkLocPos *pitpos;
    tTrkLocPos *carpos;
    tdble pitts;
    tdble carts;

    // In case there is no pit initialize the output variables
    *dL = 99999.0; // Means far far away
    *dW = 0.0;     // Any side
    if (car->_pit == NULL)
        return 1;

    pitpos = &(car->_pit->pos);
    carpos = &(car->_trkPos);

    if (carpos->seg->radius)
    {
        carts = carpos->toStart * carpos->seg->radius;
    }
    else
    {
        carts = carpos->toStart;
    }
    if (pitpos->seg->radius)
    {
        pitts = pitpos->toStart * pitpos->seg->radius;
    }
    else
    {
        pitts = pitpos->toStart;
    }

    *dL = pitpos->seg->lgfromstart - carpos->seg->lgfromstart + pitts - carts;
    if (*dL < 0)
    {
        *dL += track->length;
    }

    *dW = pitpos->toRight - carpos->toRight;

    return 0;
}
