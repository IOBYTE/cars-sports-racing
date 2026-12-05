/************************************************************************************************

    file                 : easymesh.cpp
    author		 : Bojan NICENO
    Original Location    : http://www-dinma.univ.trieste.it/~nirftc/research/easymesh/easymesh.html
    modified             : Eric Espie (eric.espie@torcs.org)
    copyright            : Bojan NICENO & Eric Espie (parts)
    version              : $Id: easymesh.cpp 9073 2023-07-02 20:03:08Z iobyte $

 ************************************************************************************************/

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include <robottools.h>
#include <tgf.h>
#include <track.h>
#include <portability.h>

#include "ac3d.h"
#include "easymesh.h"
#include "elevation.h"
#include "objects.h"
#include "relief.h"
#include "trackgen.h"

static tdble Margin;
static tdble ExtHeight;
static tdble GridStep;
static tdble TrackStep;
static char buf[1024];
static const char *TexName;
static tdble TexSize;
static tdble TexRand;

#ifndef max
#define max(a, b) (((a) > (b)) ? (a) : (b))
#endif
#ifndef min
#define min(a, b) (((a) < (b)) ? (a) : (b))
#endif
#ifndef PI
#define PI 3.14159265359
#endif

#define SMALL 1e-10
#define GREAT 1e+10

#define ON 0
#define OFF -1  /* element is switched off */
#define WAIT -2 /* node is waiting (it is a corner node) */
#define A 3
#define D 4
#define W 5

#define MAX_NODES 15000

/*-----------------------------+
|  definitions for the chains  |
+-----------------------------*/
#define CLOSED 0
#define OPEN 1
#define INSIDE 2

struct ele
{
    int i, j, k;
    int ei, ej, ek;
    int si, sj, sk;

    int mark;  /* is it off (ON or OFF) */
    int state; /* is it (D)one, (A)ctive or (W)aiting */
    int material;

    double xv, yv, xin, yin, R, r, Det;

    int new_numb; /* used for renumeration */

    int refused; /* whether new_node() put no node for it (see classify()): until it changes */
} elem[MAX_NODES * 2];

struct sid
{
    int ea, eb;     /* left and right element */
    int a, b, c, d; /* left, right, start and end point */

    int mark; /* is it off, is on the boundary */

    int new_numb; /* used for renumeration */

    double s;
} side[MAX_NODES * 3];

struct nod
{
    double x, y, z, F;

    double sumx, sumy;
    int    Nne;

    int mark;             /* is it off */

    int next;             /* next node in the boundary chain */
    int chain;            /* on which chains is the node */
    int inserted;

    int new_numb;         /* used for renumeration */
};

struct nod node[MAX_NODES], *point;

struct seg
{
    int n0, n1;
    int N;
    int chain;
    int bound;
    int mark;
};

struct seg *segment;

struct chai
{
    int s0, s1, type;
} * chain;

int Ne, Nn, Ns, Nc, Fl; /* number of: elements, nodes, sides */

double xmax, xmin, ymax, ymin;

static std::vector<Ac3d::Object> Groups;

static float GroupSize;
static float XGroupOffset;
static float YGroupOffset;
static int XGroupNb;

void swap_side(int s);

/*=========================================================================*/
double area(struct nod *na, struct nod *nb, struct nod *nc)
{
    return 0.5 * (((*nb).x - (*na).x) * ((*nc).y - (*na).y) - ((*nb).y - (*na).y) * ((*nc).x - (*na).x));
}
/*-------------------------------------------------------------------------*/

/*=========================================================================*/
double dist(struct nod *na, struct nod *nb)
{
    return sqrt(((*nb).x - (*na).x) * ((*nb).x - (*na).x) + ((*nb).y - (*na).y) * ((*nb).y - (*na).y));
}
/*-------------------------------------------------------------------------*/

/*=========================================================================*/
int in_elem(struct nod *n)
{
    int e;

    for (e = 0; e < Ne; e++)
    { /* This must search through all elements ?? */
        if (area(n, &node[elem[e].i], &node[elem[e].j]) >= 0.0 && area(n, &node[elem[e].j], &node[elem[e].k]) >= 0.0 &&
            area(n, &node[elem[e].k], &node[elem[e].i]) >= 0.0)
        {
            break;
        }
    }
    return e;
}
/*-in_elem-----------------------------------------------------------------*/

/*=========================================================================*/
/* How much nearer than the circumcircle a node must be for bowyer() to swap a side:
   four nodes on one circle (to rounding) would otherwise swap the side back and forth
   for ever */
static const double BOWYER_INSIDE = 1.0 - 1e-9;

void bowyer(int n, int spac)
{
    int e, s, swap;
    struct nod vor;
    /* a pass swaps at least one side: more passes than sides means it's going round */
    long passes = 0;

    do
    {
        if (++passes > 4L * Ns + 100)
        {
            fprintf(stderr, "\nWarning: EasyMesh stopped swapping sides round the node (%f, %f): they kept swapping\n", node[n].x,
                    node[n].y);
            break;
        }
        swap = 0;
        for (s = 0; s < Ns; s++)
        {
            if (side[s].mark == 0)
            {
                if (side[s].a == n)
                {
                    e = side[s].eb;
                    if (e != OFF)
                    {
                        vor.x = elem[e].xv;
                        vor.y = elem[e].yv;
                        if (dist(&vor, &node[n]) < elem[e].R * BOWYER_INSIDE)
                        {
                            swap_side(s);
                            swap = 1;
                        }
                    }
                }
                else
                {
                    if (side[s].b == n)
                    {
                        e = side[s].ea;
                        if (e != OFF)
                        {
                            vor.x = elem[e].xv;
                            vor.y = elem[e].yv;
                            if (dist(&vor, &node[n]) < elem[e].R * BOWYER_INSIDE)
                            {
                                swap_side(s);
                                swap = 1;
                            }
                        }
                    }
                }
            }
        }
    } while (swap == 1);
}
/*-bowyer------------------------------------------------------------------*/

/*=========================================================================*/
/*---------------------------------------------------+
|  This function calculates radii of inscribed and   |
|  circumscribed circle for a given element (int e)  |
+---------------------------------------------------*/
void circles(int e)
{
    double x, y, xi, yi, xj, yj, xk, yk, xij, yij, xjk, yjk, num, den;
    double si, sj, sk, O;

    xi = node[elem[e].i].x;
    yi = node[elem[e].i].y;
    xj = node[elem[e].j].x;
    yj = node[elem[e].j].y;
    xk = node[elem[e].k].x;
    yk = node[elem[e].k].y;

    xij = 0.5 * (xi + xj);
    yij = 0.5 * (yi + yj);
    xjk = 0.5 * (xj + xk);
    yjk = 0.5 * (yj + yk);

    num = (xij - xjk) * (xj - xi) + (yij - yjk) * (yj - yi);
    den = (xj - xi) * (yk - yj) - (xk - xj) * (yj - yi);

    if (den > 0)
    {
        elem[e].xv = x = xjk + num / den * (yk - yj);
        elem[e].yv = y = yjk - num / den * (xk - xj);
        elem[e].R = sqrt((xi - x) * (xi - x) + (yi - y) * (yi - y));
    }

    si = side[elem[e].si].s;
    sj = side[elem[e].sj].s;
    sk = side[elem[e].sk].s;
    O = si + sj + sk;
    elem[e].Det = xi * (yj - yk) - xj * (yi - yk) + xk * (yi - yj);

    elem[e].xin = (xi * si + xj * sj + xk * sk) / O;
    elem[e].yin = (yi * si + yj * sj + yk * sk) / O;

    elem[e].r = elem[e].Det / O;
}
/*-circles-----------------------------------------------------------------*/

/*=========================================================================*/
/*----------------------------------------------------------------+
|  This function calculates the value of the spacing function in  |
|  a new node 'n' which is inserted in element 'e' by a linear    |
|  approximation from the values of the spacing function in the   |
|  elements nodes.                                                |
+----------------------------------------------------------------*/
void spacing(int e, int n)
{
    double dxji, dxki, dyji, dyki, dx_i, dy_i, det, a, b;

    dxji = node[elem[e].j].x - node[elem[e].i].x;
    dyji = node[elem[e].j].y - node[elem[e].i].y;
    dxki = node[elem[e].k].x - node[elem[e].i].x;
    dyki = node[elem[e].k].y - node[elem[e].i].y;
    dx_i = node[n].x - node[elem[e].i].x;
    dy_i = node[n].y - node[elem[e].i].y;

    det = dxji * dyki - dxki * dyji;

    a = (+dyki * dx_i - dxki * dy_i) / det;
    b = (-dyji * dx_i + dxji * dy_i) / det;

    node[n].F =
        node[elem[e].i].F + a * (node[elem[e].j].F - node[elem[e].i].F) + b * (node[elem[e].k].F - node[elem[e].i].F);
}
/*-spacing-----------------------------------------------------------------*/

/* Below this, a length or an area is zero for the mesh's geometry (as TORCS's easymesh) */
static const double GEOMETRY_EPSILON = 1e-10;

/* Whether the points first and second lie strictly on opposite sides of the line
   from lineStart to lineEnd (as TORCS's easymesh) */
static bool nodesAreOnOppositeSides(struct nod *lineStart, struct nod *lineEnd, struct nod *first, struct nod *second)
{
    const double firstArea = area(lineStart, lineEnd, first);
    const double secondArea = area(lineStart, lineEnd, second);
    return (firstArea > GEOMETRY_EPSILON && secondArea < -GEOMETRY_EPSILON) ||
           (firstArea < -GEOMETRY_EPSILON && secondArea > GEOMETRY_EPSILON);
}

/* Whether two line segments cross each other away from their ends (as TORCS's easymesh) */
static bool segmentsProperlyIntersect(struct nod *firstStart, struct nod *firstEnd, struct nod *secondStart,
                                      struct nod *secondEnd)
{
    return nodesAreOnOppositeSides(firstStart, firstEnd, secondStart, secondEnd) &&
           nodesAreOnOppositeSides(secondStart, secondEnd, firstStart, firstEnd);
}

/*=========================================================================*/
/*-----------------------------------------------------------------------+
|  Makes the boundary side between the nodes n0 and n1 a side of the     |
|  mesh, and marks it (as TORCS's easymesh recoverConstraintSide). Once  |
|  both its nodes are in, a boundary side is usually already in the      |
|  mesh; where two boundaries come very close, it can be missing, and    |
|  the boundary leaks: triangles can then cross it, or terrain can go    |
|  missing. The free sides crossing it are flipped, one at a time, until |
|  it's there. Returns the side, or OFF when it can't be made.           |
+-----------------------------------------------------------------------*/
static int recoverConstraintSide(int n0, int n1, int mark)
{
    const int maximumFlips = Ns * 2;

    for (int flips = 0; flips <= maximumFlips; flips++)
    {
        int s;
        for (s = 3; s < Ns; s++)
        {
            if ((side[s].c == n0 && side[s].d == n1) || (side[s].c == n1 && side[s].d == n0))
            {
                side[s].mark = mark;
                return s;
            }
        }
        /* flip a free side that crosses it, where the two triangles on it make a
           convex quadrilateral and its other diagonal doesn't cross it too */
        for (s = 3; s < Ns; s++)
        {
            if (side[s].mark != 0 || side[s].ea == OFF || side[s].eb == OFF)
            {
                continue;
            }
            const int c = side[s].c;
            const int d = side[s].d;
            if (!segmentsProperlyIntersect(&node[n0], &node[n1], &node[c], &node[d]))
            {
                continue;
            }
            const int a = side[s].a;
            const int b = side[s].b;
            if (a == OFF || b == OFF || !nodesAreOnOppositeSides(&node[a], &node[b], &node[c], &node[d]) ||
                segmentsProperlyIntersect(&node[n0], &node[n1], &node[a], &node[b]))
            {
                continue;
            }
            swap_side(s);
            break;
        }
        if (s == Ns)
        {
            break; /* no side left to flip */
        }
    }
    return OFF;
}

/* The boundary side between the nodes n0 and n1 must be in the mesh: the mesh
   would leak there otherwise */
static void requireConstraintSide(int n0, int n1, int mark)
{
    if (recoverConstraintSide(n0, n1, mark) == OFF)
    {
        fprintf(stderr, "\nError: EasyMesh cannot recover the boundary side from (%f, %f) to (%f, %f): the terrain's boundary crosses itself there\n", node[n0].x,
                node[n0].y, node[n1].x, node[n1].y);
        exit(1);
    }
}
/*-recoverConstraintSide---------------------------------------------------*/

/*=========================================================================*/
int insert_node(double x, double y, double z, int spac, int prev_n, int prev_s_mark, int mark, int next_s_mark,
                int next_n)
{
    int i, j, k, e, ej, ek, s, si, sj, sk;
    // int   ei;
    double sx, sy;

    if (Nn >= MAX_NODES)
    {
        fprintf(stderr, "\nError: EasyMesh has too many nodes, resize MAX_NODES... > %d\n", MAX_NODES);
        exit(1);
    }

    /* A point outside the mesh's bounds isn't inserted, and fails (-1, not an
       element): the bounds are checked before the node is counted, so a rejected
       point leaves no empty node (at 0, 0, 0) in the mesh */
    if ((x < xmin) || (x > xmax) || (y < ymin) || (y > ymax))
    {
        fprintf(stderr, "\nWarning: EasyMesh doesn't insert the point (%f, %f), outside the mesh's bounds\n", x, y);
        return -1;
        /* 	if (x < xmin) x = xmin; */
        /* 	if (x > xmax) x = xmax; */
        /* 	if (y < ymin) y = ymin; */
        /* 	if (y > ymax) y = ymax; */
    }

    Nn++; /* one new node */
          // if ((Nn % 100) == 0) {
    printf("\r%d Nodes", Nn);
    fflush(stdout);
    //}

    node[Nn - 1].x = x;
    node[Nn - 1].y = y;
    node[Nn - 1].z = z;
    node[Nn - 1].mark = mark;

    /* find the element which contains new node */
    e = in_elem(&node[Nn - 1]);

    /* No element contains it (in_elem() then returns Ne, past the elements): a
       boundary node can't be left out, so trackgen stops (as TORCS's easymesh); a
       new node the refinement wanted (spac ON) isn't inserted, and isn't counted */
    if (e >= Ne)
    {
        if (spac != ON)
        {
            fprintf(stderr, "\nError: EasyMesh: no element contains node (%f, %f)\n", x, y);
            exit(1);
        }
        fprintf(stderr, "\nWarning: EasyMesh: no element contains the candidate node (%f, %f): not inserted\n", x, y);
        Nn--;
        memset(&node[Nn], 0, sizeof(node[Nn]));
        return -1;
    }

    /* A new node the refinement wanted in an element that's been erased (outside
       the mesh's boundary: new_node's candidates can fall outside the domain) isn't
       inserted either. It would split that element, and the new elements aren't
       erased: triangles outside the boundary, out to the corners of the triangle
       every node was inserted into, written at (0, 0, 0) */
    if (spac == ON && elem[e].mark == OFF)
    {
        Nn--;
        memset(&node[Nn], 0, sizeof(node[Nn]));
        return -1;
    }

    /* nor one where there's a node already (a corner of the element it's in): it
       would make triangles of no area, and be asked for again and again */
    if (spac == ON)
    {
        const int corners[3] = {elem[e].i, elem[e].j, elem[e].k};
        for (int corner : corners)
        {
            if (fabs(node[corner].x - x) < 1e-6 && fabs(node[corner].y - y) < 1e-6)
            {
                Nn--;
                memset(&node[Nn], 0, sizeof(node[Nn]));
                return -1;
            }
        }
    }

    /* calculate the spacing function in the new node */
    if (spac == ON)
    {
        spacing(e, Nn - 1);
    }

    i = elem[e].i;
    j = elem[e].j;
    k = elem[e].k;
    // ei = elem[e].ei; // Never used
    ej = elem[e].ej;
    ek = elem[e].ek;
    si = elem[e].si;
    sj = elem[e].sj;
    sk = elem[e].sk;

    Ne += 2;
    Ns += 3;

    /*---------------+
    |  new elements  |
    +---------------*/
    /* the element split, and the two new ones: their shapes are new */
    elem[e].refused = 0;
    elem[Ne - 2].refused = 0;
    elem[Ne - 1].refused = 0;
    elem[Ne - 2].mark = ON;
    elem[Ne - 1].mark = ON;

    elem[Ne - 2].i = Nn - 1;
    elem[Ne - 2].j = k;
    elem[Ne - 2].k = i;
    elem[Ne - 1].i = Nn - 1;
    elem[Ne - 1].j = i;
    elem[Ne - 1].k = j;

    elem[Ne - 2].ei = ej;
    elem[Ne - 2].ej = Ne - 1;
    elem[Ne - 2].ek = e;
    elem[Ne - 1].ei = ek;
    elem[Ne - 1].ej = e;
    elem[Ne - 1].ek = Ne - 2;

    elem[Ne - 2].si = sj;
    elem[Ne - 2].sj = Ns - 2;
    elem[Ne - 2].sk = Ns - 3;
    elem[Ne - 1].si = sk;
    elem[Ne - 1].sj = Ns - 1;
    elem[Ne - 1].sk = Ns - 2;

    /*------------+
    |  new sides  |
    +------------*/
    side[Ns - 3].c = k;
    side[Ns - 3].d = Nn - 1; /* c-d */
    side[Ns - 3].a = j;
    side[Ns - 3].b = i; /* a-b */
    side[Ns - 3].ea = e;
    side[Ns - 3].eb = Ne - 2;

    side[Ns - 2].c = i;
    side[Ns - 2].d = Nn - 1; /* c-d */
    side[Ns - 2].a = k;
    side[Ns - 2].b = j; /* a-b */
    side[Ns - 2].ea = Ne - 2;
    side[Ns - 2].eb = Ne - 1;

    side[Ns - 1].c = j;
    side[Ns - 1].d = Nn - 1; /* c-d */
    side[Ns - 1].a = i;
    side[Ns - 1].b = k; /* a-b */
    side[Ns - 1].ea = Ne - 1;
    side[Ns - 1].eb = e;

    for (s = 1; s <= 3; s++)
    {
        sx = node[side[Ns - s].c].x - node[side[Ns - s].d].x;
        sy = node[side[Ns - s].c].y - node[side[Ns - s].d].y;
        side[Ns - s].s = sqrt(sx * sx + sy * sy);
    }

    elem[e].i = Nn - 1;
    elem[e].ej = Ne - 2;
    elem[e].ek = Ne - 1;
    elem[e].sj = Ns - 3;
    elem[e].sk = Ns - 1;

    if (side[si].a == i)
    {
        side[si].a = Nn - 1;
        side[si].ea = e;
    }
    if (side[si].b == i)
    {
        side[si].b = Nn - 1;
        side[si].eb = e;
    }

    if (side[sj].a == j)
    {
        side[sj].a = Nn - 1;
        side[sj].ea = Ne - 2;
    }
    if (side[sj].b == j)
    {
        side[sj].b = Nn - 1;
        side[sj].eb = Ne - 2;
    }

    if (side[sk].a == k)
    {
        side[sk].a = Nn - 1;
        side[sk].ea = Ne - 1;
    }
    if (side[sk].b == k)
    {
        side[sk].b = Nn - 1;
        side[sk].eb = Ne - 1;
    }

    if (ej != -1)
    {
        if (elem[ej].ei == e)
        {
            elem[ej].ei = Ne - 2;
        }
        if (elem[ej].ej == e)
        {
            elem[ej].ej = Ne - 2;
        }
        if (elem[ej].ek == e)
        {
            elem[ej].ek = Ne - 2;
        }
    }

    if (ek != -1)
    {
        if (elem[ek].ei == e)
        {
            elem[ek].ei = Ne - 1;
        }
        if (elem[ek].ej == e)
        {
            elem[ek].ej = Ne - 1;
        }
        if (elem[ek].ek == e)
        {
            elem[ek].ek = Ne - 1;
        }
    }

    /* Find circumenters for two new elements,
       and for the one who's segment has changed */
    circles(e);
    circles(Ne - 2);
    circles(Ne - 1);

    bowyer(Nn - 1, spac);

    /*-------------------------------------------------+
    |  NEW ! Insert boundary conditions for the sides  |
    +-------------------------------------------------*/
    bool prevFound = false, nextFound = false;
    for (s = 3; s < Ns; s++)
    {
        if (side[s].c == prev_n && side[s].d == Nn - 1)
        {
            side[s].mark = prev_s_mark;
            prevFound = true;
        }
        if (side[s].d == prev_n && side[s].c == Nn - 1)
        {
            side[s].mark = prev_s_mark;
            prevFound = true;
        }
        if (side[s].c == next_n && side[s].d == Nn - 1)
        {
            side[s].mark = next_s_mark;
            nextFound = true;
        }
        if (side[s].d == next_n && side[s].c == Nn - 1)
        {
            side[s].mark = next_s_mark;
            nextFound = true;
        }
    }

    /* a boundary side that isn't in the mesh yet (two boundaries very close) is
       made one, so the boundary doesn't leak; where it's there already, as it
       usually is, nothing changes */
    if (prev_n != OFF && !prevFound)
    {
        requireConstraintSide(prev_n, Nn - 1, prev_s_mark);
    }
    if (next_n != OFF && !nextFound)
    {
        requireConstraintSide(Nn - 1, next_n, next_s_mark);
    }

    return e;
}
/*-insert_node-------------------------------------------------------------*/

/*=========================================================================*/
void swap_side(int s)
{
    int a, b, c, d, ea, eb, eac = 0, ead = 0, ebc = 0, ebd = 0, sad = 0, sac = 0, sbc = 0, sbd = 0;
    double sx, sy;

    ea = side[s].ea;
    eb = side[s].eb;
    /* both elements change shape: they can be refined again */
    if (ea != OFF)
    {
        elem[ea].refused = 0;
    }
    if (eb != OFF)
    {
        elem[eb].refused = 0;
    }
    a = side[s].a;
    b = side[s].b;
    c = side[s].c;
    d = side[s].d;

    if (elem[ea].ei == eb)
    {
        ead = elem[ea].ej;
        eac = elem[ea].ek;
        sad = elem[ea].sj;
        sac = elem[ea].sk;
    }

    if (elem[ea].ej == eb)
    {
        ead = elem[ea].ek;
        eac = elem[ea].ei;
        sad = elem[ea].sk;
        sac = elem[ea].si;
    }

    if (elem[ea].ek == eb)
    {
        ead = elem[ea].ei;
        eac = elem[ea].ej;
        sad = elem[ea].si;
        sac = elem[ea].sj;
    }

    if (elem[eb].ei == ea)
    {
        ebc = elem[eb].ej;
        ebd = elem[eb].ek;
        sbc = elem[eb].sj;
        sbd = elem[eb].sk;
    }

    if (elem[eb].ej == ea)
    {
        ebc = elem[eb].ek;
        ebd = elem[eb].ei;
        sbc = elem[eb].sk;
        sbd = elem[eb].si;
    }

    if (elem[eb].ek == ea)
    {
        ebc = elem[eb].ei;
        ebd = elem[eb].ej;
        sbc = elem[eb].si;
        sbd = elem[eb].sj;
    }

    elem[ea].i = a;
    elem[ea].j = b;
    elem[ea].k = d;
    elem[ea].ei = ebd;
    elem[ea].ej = ead;
    elem[ea].ek = eb;
    elem[ea].si = sbd;
    elem[ea].sj = sad;
    elem[ea].sk = s;

    elem[eb].i = a;
    elem[eb].j = c;
    elem[eb].k = b;
    elem[eb].ei = ebc;
    elem[eb].ej = ea;
    elem[eb].ek = eac;
    elem[eb].si = sbc;
    elem[eb].sj = s;
    elem[eb].sk = sac;

    if (eac != -1)
    {
        if (elem[eac].ei == ea)
        {
            elem[eac].ei = eb;
        }
        if (elem[eac].ej == ea)
        {
            elem[eac].ej = eb;
        }
        if (elem[eac].ek == ea)
        {
            elem[eac].ek = eb;
        }
    }

    if (ebd != -1)
    {
        if (elem[ebd].ei == eb)
        {
            elem[ebd].ei = ea;
        }
        if (elem[ebd].ej == eb)
        {
            elem[ebd].ej = ea;
        }
        if (elem[ebd].ek == eb)
        {
            elem[ebd].ek = ea;
        }
    }

    if (side[sad].ea == ea)
    {
        side[sad].a = b;
    }
    if (side[sad].eb == ea)
    {
        side[sad].b = b;
    }

    if (side[sbc].ea == eb)
    {
        side[sbc].a = a;
    }
    if (side[sbc].eb == eb)
    {
        side[sbc].b = a;
    }

    if (side[sbd].ea == eb)
    {
        side[sbd].ea = ea;
        side[sbd].a = a;
    }
    if (side[sbd].eb == eb)
    {
        side[sbd].eb = ea;
        side[sbd].b = a;
    }

    if (a < b)
    {
        side[s].c = a;
        side[s].d = b;
        side[s].a = d;
        side[s].b = c;
        side[s].ea = ea;
        side[s].eb = eb;
    }
    else
    {
        side[s].c = b;
        side[s].d = a;
        side[s].a = c;
        side[s].b = d;
        side[s].ea = eb;
        side[s].eb = ea;
    }

    sx = node[side[s].c].x - node[side[s].d].x;
    sy = node[side[s].c].y - node[side[s].d].y;
    side[s].s = sqrt(sx * sx + sy * sy);

    if (side[sac].ea == ea)
    {
        side[sac].ea = eb;
        side[sac].a = b;
    }
    if (side[sac].eb == ea)
    {
        side[sac].eb = eb;
        side[sac].b = b;
    }

    if (side[sad].ea == ea)
    {
        side[sad].a = b;
    }
    if (side[sad].eb == ea)
    {
        side[sad].b = b;
    }

    if (side[sbc].ea == eb)
    {
        side[sbc].a = a;
    }
    if (side[sbc].eb == eb)
    {
        side[sbc].b = a;
    }

    if (side[sbd].ea == eb)
    {
        side[sbd].ea = ea;
        side[sbd].a = a;
    }
    if (side[sbd].eb == eb)
    {
        side[sbd].eb = ea;
        side[sbd].b = a;
    }

    circles(ea);
    circles(eb);
}
/*-swap_side---------------------------------------------------------------*/

/*=========================================================================*/
void erase()
{
    int s, n, e;

    int a, b, c;

    /*--------------------------+
    |                           |
    |  Negative area check for  |
    |  elimination of elements  |
    |                           |
    +--------------------------*/
    for (e = 0; e < Ne; e++)
    {
        if ((node[elem[e].i].chain == node[elem[e].j].chain) && (node[elem[e].j].chain == node[elem[e].k].chain) &&
            (chain[node[elem[e].i].chain].type == CLOSED))
        {
            a = min(min(elem[e].i, elem[e].j), elem[e].k);
            c = max(max(elem[e].i, elem[e].j), elem[e].k);
            b = elem[e].i + elem[e].j + elem[e].k - a - c;

            if (a < 3)
            {
                elem[e].mark = OFF;
            }
            else
            {
                if (area(&node[a], &node[b], &node[c]) < 0.0)
                {
                    elem[e].mark = OFF;
                }
            }
        }
    }

    /* An element with a corner of the triangle every node was inserted into (nodes
       0 to 2, switched off below) is outside the mesh's boundary. The test above
       drops those whose other corners are on a closed boundary; one with a corner
       elsewhere (where the boundary wasn't followed) was kept, and written with
       that corner unset, at (0, 0, 0): a stray triangle. It's dropped too. */
    for (e = 0; e < Ne; e++)
    {
        if (elem[e].mark != OFF && (elem[e].i < 3 || elem[e].j < 3 || elem[e].k < 3))
        {
            const int corners[3] = {elem[e].i, elem[e].j, elem[e].k};
            fprintf(stderr, "\nWarning: EasyMesh dropped a triangle outside the terrain's boundary, at");
            for (int corner : corners)
            {
                if (corner >= 3)
                {
                    fprintf(stderr, " (%f, %f)", node[corner].x, node[corner].y);
                }
            }
            fprintf(stderr, "\n");
            elem[e].mark = OFF;
        }
    }

    for (e = 0; e < Ne; e++)
    {
        if (elem[e].ei != OFF && elem[elem[e].ei].mark == OFF)
        {
            elem[e].ei = OFF;
        }
        if (elem[e].ej != OFF && elem[elem[e].ej].mark == OFF)
        {
            elem[e].ej = OFF;
        }
        if (elem[e].ek != OFF && elem[elem[e].ek].mark == OFF)
        {
            elem[e].ek = OFF;
        }
    }

    /*-----------------------+
    |                        |
    |  Elimination of sides  |
    |                        |
    +-----------------------*/
    for (s = 0; s < 3; s++)
    {
        side[s].mark = OFF;
    }

    for (s = 3; s < Ns; s++)
    {
        if ((elem[side[s].ea].mark == OFF) && (elem[side[s].eb].mark == OFF))
        {
            side[s].mark = OFF;
        }
    }

    for (s = 3; s < Ns; s++)
    {
        if (side[s].mark != OFF)
        {
            if (elem[side[s].ea].mark == OFF)
            {
                side[s].ea = OFF;
                side[s].a = OFF;
            }
            if (elem[side[s].eb].mark == OFF)
            {
                side[s].eb = OFF;
                side[s].b = OFF;
            }
        }
    }

    /*-----------------------+
    |                        |
    |  Elimination of nodes  |
    |                        |
    +-----------------------*/
    for (n = 0; n < 3; n++)
    {
        node[n].mark = OFF;
    }
}
/*-erase-------------------------------------------------------------------*/

/*=========================================================================*/
void diamond(void)
{
    int ea, eb, eac = 0, ead = 0, ebc = 0, ebd = 0, s;

    for (s = 0; s < Ns; s++)
    {

        if (side[s].mark != OFF)
        {
            ea = side[s].ea;
            eb = side[s].eb;
            if (ea == OFF || eb == OFF)
                continue;

            if (elem[ea].ei == eb)
            {
                ead = elem[ea].ej;
                eac = elem[ea].ek;
            }
            if (elem[ea].ej == eb)
            {
                ead = elem[ea].ek;
                eac = elem[ea].ei;
            }
            if (elem[ea].ek == eb)
            {
                ead = elem[ea].ei;
                eac = elem[ea].ej;
            }
            if (elem[eb].ei == ea)
            {
                ebc = elem[eb].ej;
                ebd = elem[eb].ek;
            }
            if (elem[eb].ej == ea)
            {
                ebc = elem[eb].ek;
                ebd = elem[eb].ei;
            }
            if (elem[eb].ek == ea)
            {
                ebc = elem[eb].ei;
                ebd = elem[eb].ej;
            }

            if ((eac == OFF || elem[eac].state == D) && (ebc == OFF || elem[ebc].state == D) &&
                (ead == OFF || elem[ead].state == D) && (ebd == OFF || elem[ebd].state == D))
            {
                elem[ea].state = D;
                elem[eb].state = D;
            }
        }
    }
}
/*-diamond-----------------------------------------------------------------*/

/*=========================================================================*/
int classify(void)
/*----------------------------------------------------------+
|  This function searches through all elements every time.  |
|  Some optimisation will definitely bee needed             |
|                                                           |
|  But it also must me noted, that this function defines    |
|  the strategy for insertion of new nodes                  |
|                                                           |
|  It's MUCH MUCH better when the ugliest element is found  |
|  as one with highest ratio of R/r !!! (before it was      |
|  element with greater R)                                  |
+----------------------------------------------------------*/
{
    int e, ei, ej, ek, si, sj, sk;
    double ratio = 0.7, F;

    int ugly = OFF;

    for (e = 0; e < Ne; e++)
    {
        if (elem[e].mark != OFF)
        {
            ei = elem[e].ei;
            ej = elem[e].ej;
            ek = elem[e].ek;

            F = (node[elem[e].i].F + node[elem[e].j].F + node[elem[e].k].F) / 3.0;

            elem[e].state = W;

            /* new_node() put no node for it (its node would fall outside the
               domain, say): as if done, so the refinement goes on with the others */
            if (elem[e].refused)
            {
                elem[e].state = D;
            }

            /*--------------------------+
            |  0.577 is ideal triangle  |
            +--------------------------*/
            if (elem[e].R < 0.700 * F)
            {
                elem[e].state = D; /* 0.0866; 0.07 */
            }

            /*------------------------+
            |  even this is possible  |
            +------------------------*/
            if (ei != OFF && ej != OFF && ek != OFF)
            {
                if (elem[ei].state == D && elem[ej].state == D && elem[ek].state == D)
                {
                    elem[e].state = D;
                }
            }
        }
    }

    /*--------------------------------------+
    |  Diamond check. Is it so important ?  |
    +--------------------------------------*/
    diamond();

    /*------------------------------------------------+
    |  First part of the trick:                       |
    |    search through the elements on the boundary  |
    +------------------------------------------------*/
    for (e = 0; e < Ne; e++)
    {
        if (elem[e].mark != OFF && elem[e].state != D)
        {
            si = elem[e].si;
            sj = elem[e].sj;
            sk = elem[e].sk;

            if (side[si].mark != 0)
            {
                elem[e].state = A;
            }
            if (side[sj].mark != 0)
            {
                elem[e].state = A;
            }
            if (side[sk].mark != 0)
            {
                elem[e].state = A;
            }

            if (elem[e].state == A && elem[e].R / elem[e].r > ratio)
            {
                ratio = max(ratio, elem[e].R / elem[e].r);
                ugly = e;
            }
        }
    }

    /*-------------------------------------------------+
      |  Second part of the trick:                       |
      |    if non-acceptable element on the boundary is  |
      |    found, ignore the elements inside the domain  |
      +-------------------------------------------------*/
    if (ugly == OFF)
    {
        for (e = 0; e < Ne; e++)
        {
            if (elem[e].mark != OFF)
            {
                if (elem[e].state != D)
                {
                    ei = elem[e].ei;
                    ej = elem[e].ej;
                    ek = elem[e].ek;

                    if (ei != OFF)
                    {
                        if (elem[ei].state == D)
                        {
                            elem[e].state = A;
                        }
                    }
                    if (ej != OFF)
                    {
                        if (elem[ej].state == D)
                        {
                            elem[e].state = A;
                        }
                    }
                    if (ek != OFF)
                    {
                        if (elem[ek].state == D)
                        {
                            elem[e].state = A;
                        }
                    }
                    if (elem[e].state == A && elem[e].R / elem[e].r > ratio)
                    {
                        ratio = max(ratio, elem[e].R / elem[e].r);
                        ugly = e;
                    }
                }
            }
        }
    }

    return ugly;
}
/*-classify----------------------------------------------------------------*/

/*=========================================================================*/
/*---------------------------------------------------+
|  This function is very important.                  |
|  It determines the position of the inserted node.  |
+---------------------------------------------------*/
/* how many candidate nodes new_node() skipped, by why (see reportSkipped) */
static std::map<std::string, int> skippedCandidates;

/* Counts why new_node() put no node: that element is refined no further (new_node) */
static void skipCandidate(const char *reason)
{
    skippedCandidates[reason]++;
}

/* Says, once a mesh is made, how many candidate nodes were skipped and why: a
   circumcenter on the side is ordinary (a triangle that's refined enough there),
   the others are warnings (numbers that went wrong) */
static void reportSkipped()
{
    for (const auto &skipped : skippedCandidates)
    {
        if (skipped.first == "circumcenter on the side")
        {
            printf("EasyMesh: %d triangles refined no further (their node would be on a side)\n", skipped.second);
        }
        else
        {
            fprintf(stderr, "\nWarning: EasyMesh skipped %d candidate nodes (%s): those triangles are refined no further\n",
                    skipped.second, skipped.first.c_str());
        }
    }
    skippedCandidates.clear();
}

static void new_node_for(int ugly);

/* Puts a node for the ugliest element; when none is put (see skipCandidate, and
   insert_node's refusals), the element is refused, and the next is refined */
void new_node(int ugly)
{
    assert(ugly != OFF);
    const int before = Nn;
    new_node_for(ugly);
    if (Nn == before)
    {
        elem[ugly].refused = 1;
    }
}

static void new_node_for(int ugly)
{

    int s = OFF, n = 0;
    double xM, yM, zM, p, q, qx, qy, rhoM, rho_M, d;

    struct nod Ca;

    /*-------------------------------------------------------------------------+
      |  It's obvious that elements which are near the boundary, will come into  |
      |  play first.                                                             |
      |                                                                          |
      |  However, some attention has to be payed for the case when two accepted  |
      |  elements surround the ugly one                                          |
      |                                                                          |
      |  What if new points falls outside the domain                             |
      +-------------------------------------------------------------------------*/
    if ((elem[ugly].ei != OFF) && (elem[elem[ugly].ei].state == D))
    {
        s = elem[ugly].si;
        n = elem[ugly].i;
    }
    if ((elem[ugly].ej != OFF) && (elem[elem[ugly].ej].state == D))
    {
        s = elem[ugly].sj;
        n = elem[ugly].j;
    }
    if ((elem[ugly].ek != OFF) && (elem[elem[ugly].ek].state == D))
    {
        s = elem[ugly].sk;
        n = elem[ugly].k;
    }
    if ((elem[ugly].si != OFF) && (side[elem[ugly].si].mark > 0))
    {
        s = elem[ugly].si;
        n = elem[ugly].i;
    }
    if ((elem[ugly].sj != OFF) && (side[elem[ugly].sj].mark > 0))
    {
        s = elem[ugly].sj;
        n = elem[ugly].j;
    }
    if ((elem[ugly].sk != OFF) && (side[elem[ugly].sk].mark > 0))
    {
        s = elem[ugly].sk;
        n = elem[ugly].k;
    }
    if (s == OFF)
    {
        return;
    }

    xM = 0.5 * (node[side[s].c].x + node[side[s].d].x);
    yM = 0.5 * (node[side[s].c].y + node[side[s].d].y);
    zM = 0.5 * (node[side[s].c].z + node[side[s].d].z);

    Ca.x = elem[ugly].xv;
    Ca.y = elem[ugly].yv;

    p = 0.5 * side[s].s; /* not checked */

    qx = Ca.x - xM;
    qy = Ca.y - yM;
    q = sqrt(qx * qx + qy * qy);

    rhoM = 0.577 * 0.5 * (node[side[s].c].F + node[side[s].d].F);

    /* A candidate whose maths isn't real numbers is skipped: a NaN coordinate would
       get past insert_node()'s bounds check (comparisons with NaN are false) */
    if (!std::isfinite(xM) || !std::isfinite(yM) || !std::isfinite(zM) || !std::isfinite(Ca.x) ||
        !std::isfinite(Ca.y) || !std::isfinite(p) || !std::isfinite(q) || !std::isfinite(rhoM))
    {
        skipCandidate("non-finite geometry");
        return;
    }
    /* and so is one with no side to put it by, or no distance to the circumcenter
       to put it along (q divides below) */
    if (p <= GEOMETRY_EPSILON)
    {
        skipCandidate("side too short");
        return;
    }
    if (q <= GEOMETRY_EPSILON)
    {
        skipCandidate("circumcenter on the side");
        return;
    }

    rho_M = min(max(rhoM, p), 0.5 * (p * p + q * q) / q);
    if (!std::isfinite(rho_M))
    {
        skipCandidate("non-finite radius");
        return;
    }

    if (rho_M < p)
    {
        d = rho_M;
    }
    else
    {
        const double radicand = rho_M * rho_M - p * p;
        if (!std::isfinite(radicand) || radicand < 0.0)
        {
            skipCandidate("no distance");
            return;
        }
        d = rho_M + sqrt(radicand);
    }
    if (!std::isfinite(d))
    {
        skipCandidate("non-finite distance");
        return;
    }

    /*---------------------------------------------------------------------+
    |  The following line check can the new point fall outside the domain. |
    |  However, I can't remember how it works, but I believe that it is    |
    |  still a weak point of the code, particulary when there are lines    |
    |  inside the domain                                                   |
    +---------------------------------------------------------------------*/

    const double areaProduct =
        area(&node[side[s].c], &node[side[s].d], &Ca) * area(&node[side[s].c], &node[side[s].d], &node[n]);
    if (!std::isfinite(areaProduct))
    {
        skipCandidate("non-finite area");
        return;
    }
    if (areaProduct > 0.0)
    {
        const double x = xM + d * qx / q;
        const double y = yM + d * qy / q;
        if (!std::isfinite(x) || !std::isfinite(y))
        {
            skipCandidate("non-finite position");
            return;
        }
        insert_node(x, y, zM, ON, OFF, 0, 0, 0, OFF);
    }
}
/*-new_node----------------------------------------------------------------*/

/*=========================================================================*/
void neighbours()
/*--------------------------------------------------------------+
|  Counting the elements which surround each node.              |
|  It is important for the two functions: 'relax' and 'smooth'  |
+--------------------------------------------------------------*/
{
    int s;

    for (s = 0; s < Ns; s++)
    {
        if (side[s].mark == 0)
        {
            if (node[side[s].c].mark == 0)
            {
                node[side[s].c].Nne++;
            }
        }
        if (node[side[s].d].mark == 0)
        {
            node[side[s].d].Nne++;
        }
    }
}
/*-neighbours--------------------------------------------------------------*/

/*=========================================================================*/
void materials()
{
    int e, c, mater = 0, over;
    int ei, ej, ek, si, sj, sk;

    for (e = 0; e < Ne; e++)
    {
        if (elem[e].mark != OFF)
        {
            elem[e].material = OFF;
        }
    }

    for (c = 0; c < Nc; c++)
    {
        if (point[c].inserted == 0)
        {
            /* a material point that no element contains marks none (in_elem() returns Ne) */
            const int e = in_elem(&point[c]);
            if (e < Ne)
            {
                elem[e].material = point[c].mark;
                mater = ON;
            }
        }
    }

    if (mater == ON)
    {
        for (;;)
        {
            over = ON;
            for (e = 0; e < Ne; e++)
            {
                if (elem[e].mark != OFF && elem[e].material == OFF)
                {
                    ei = elem[e].ei;
                    ej = elem[e].ej;
                    ek = elem[e].ek;

                    si = elem[e].si;
                    sj = elem[e].sj;
                    sk = elem[e].sk;

                    if (ei != OFF)
                    {
                        if (elem[ei].material != OFF && side[si].mark == 0)
                        {
                            elem[e].material = elem[ei].material;
                            over = OFF;
                        }
                    }

                    if (ej != OFF)
                    {
                        if (elem[ej].material != OFF && side[sj].mark == 0)
                        {
                            elem[e].material = elem[ej].material;
                            over = OFF;
                        }
                    }

                    if (ek != OFF)
                    {
                        if (elem[ek].material != OFF && side[sk].mark == 0)
                        {
                            elem[e].material = elem[ek].material;
                            over = OFF;
                        }
                    }
                }
            }
            if (over == ON)
            {
                break;
            }
        } /* for(iter) */
    }
}
/*-materials---------------------------------------------------------------*/

/*=========================================================================*/
void relax()
{
    int s, T, E;

    for (T = 6; T >= 3; T--)
    {
        for (s = 0; s < Ns; s++)
        {
            if (side[s].mark == 0 && !(side[s].a == OFF || side[s].b == OFF || side[s].c == OFF || side[s].d == OFF))
            {
                if ((node[side[s].a].mark == 0) && (node[side[s].b].mark == 0) && (node[side[s].c].mark == 0) &&
                    (node[side[s].d].mark == 0))
                {
                    E = node[side[s].c].Nne + node[side[s].d].Nne - node[side[s].a].Nne - node[side[s].b].Nne;

                    if (E == T)
                    {
                        node[side[s].a].Nne++;
                        node[side[s].b].Nne++;
                        node[side[s].c].Nne--;
                        node[side[s].d].Nne--;
                        swap_side(s);
                    }
                }
            }
        }
    }
}
/*-relax-------------------------------------------------------------------*/

/*=========================================================================*/
int smooth()
{
    int it, s, n, e;

    for (it = 0; it < 10; it++)
    {
        for (s = 0; s < Ns; s++)
        {
            if (side[s].mark == 0)
            {
                if (node[side[s].c].mark == 0)
                {
                    node[side[s].c].sumx += node[side[s].d].x;
                    node[side[s].c].sumy += node[side[s].d].y;
                }
                if (node[side[s].d].mark == 0)
                {
                    node[side[s].d].sumx += node[side[s].c].x;
                    node[side[s].d].sumy += node[side[s].c].y;
                }
            }
        }
        for (n = 0; n < Nn; n++)
        {
            if (node[n].mark == 0)
            {
                node[n].x = node[n].sumx / node[n].Nne;
                node[n].y = node[n].sumy / node[n].Nne;
                node[n].sumx = 0.0;
                node[n].sumy = 0.0;
            }
        }
    }

    for (e = 0; e < Ne; e++)
    {
        if (elem[e].mark != OFF)
        {
            circles(e);
        }
    }

    return 0;
}
/*-smooth------------------------------------------------------------------*/

/*=========================================================================*/
void renum()
{
    int n, s, e, c, d, i, j, k;
    int new_elem = 0, new_node = 0, new_side = 0, next_e, next_s, lowest;

    for (n = 0; n < Nn; n++)
    {
        node[n].new_numb = OFF;
    }
    for (e = 0; e < Ne; e++)
    {
        elem[e].new_numb = OFF;
    }
    for (s = 0; s < Ns; s++)
    {
        side[s].new_numb = OFF;
    }

    /*-------------------------------+
    |  Searching the first element.  |
    |  It is the first which is ON   |
    +-------------------------------*/
    for (e = 0; e < Ne; e++)
    {
        if (elem[e].mark != OFF)
        {
            break;
        }
    }

    /*----------------------------------------------------------+
    |  Assigning numbers 0 and 1 to the nodes of first element  |
    +----------------------------------------------------------*/
    node[elem[e].i].new_numb = new_node;
    new_node++;
    node[elem[e].j].new_numb = new_node;
    new_node++;

    /*%%%%%%%%%%%%%%%%%%%%%%%%%
    %                         %
    %  Renumeration of nodes  %
    %                         %
    %%%%%%%%%%%%%%%%%%%%%%%%%*/
    printf("\nRenum Nodes, ");
    fflush(stdout);
    do
    {
        lowest = Nn + Nn;
        next_e = OFF;

        for (e = 0; e < Ne; e++)
        {
            if (elem[e].mark != OFF && elem[e].new_numb == OFF)
            {
                i = node[elem[e].i].new_numb;
                j = node[elem[e].j].new_numb;
                k = node[elem[e].k].new_numb;

                if (i + j + k + 2 == abs(i) + abs(j) + abs(k))
                {
                    if ((i == OFF) && (j + k) < lowest)
                    {
                        next_e = e;
                        lowest = j + k;
                    }
                    if ((j == OFF) && (i + k) < lowest)
                    {
                        next_e = e;
                        lowest = i + k;
                    }
                    if ((k == OFF) && (i + j) < lowest)
                    {
                        next_e = e;
                        lowest = i + j;
                    }
                }
            }
        }

        if (next_e != OFF)
        {
            i = node[elem[next_e].i].new_numb;
            j = node[elem[next_e].j].new_numb;
            k = node[elem[next_e].k].new_numb;

            /*----------------------------------+
            |  Assign a new number to the node  |
            +----------------------------------*/
            if (i == OFF)
            {
                node[elem[next_e].i].new_numb = new_node;
                new_node++;
            }
            if (j == OFF)
            {
                node[elem[next_e].j].new_numb = new_node;
                new_node++;
            }
            if (k == OFF)
            {
                node[elem[next_e].k].new_numb = new_node;
                new_node++;
            }
        }
    } while (next_e != OFF);

    /*%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
    %                             %
    %  Renumeration of triangles  %
    %                             %
    %%%%%%%%%%%%%%%%%%%%%%%%%%%%%*/
    printf("Triangles, ");
    fflush(stdout);
    do
    {
        lowest = Nn + Nn + Nn;
        next_e = OFF;

        for (e = 0; e < Ne; e++)
        {
            if (elem[e].mark != OFF && elem[e].new_numb == OFF)
            {
                i = node[elem[e].i].new_numb;
                j = node[elem[e].j].new_numb;
                k = node[elem[e].k].new_numb;

                if ((i + j + k) < lowest)
                {
                    next_e = e;
                    lowest = i + j + k;
                }
            }
        }

        if (next_e != OFF)
        {
            elem[next_e].new_numb = new_elem;
            new_elem++;
        }
    } while (next_e != OFF);

    /*%%%%%%%%%%%%%%%%%%%%%%%%%
    %                         %
    %  Renumeration of sides  %
    %                         %
    %%%%%%%%%%%%%%%%%%%%%%%%%*/
    printf("Sides");
    fflush(stdout);
    do
    {
        lowest = Nn + Nn;
        next_s = OFF;

        for (s = 0; s < Ns; s++)
        {
            if (side[s].mark != OFF && side[s].new_numb == OFF)
            {
                c = node[side[s].c].new_numb;
                d = node[side[s].d].new_numb;

                if ((c + d) < lowest)
                {
                    lowest = c + d;
                    next_s = s;
                }
            }
        }

        if (next_s != OFF)
        {
            side[next_s].new_numb = new_side;
            new_side++;
        }
    } while (next_s != OFF);
    printf("\n");
}
/*-renum-------------------------------------------------------------------*/

/*=========================================================================*/
int load(void)
{
    int c, n, s, M = 0, chains;
    double xt, yt, gab;
    int m;
    double xO, yO, zO, xN, yN, zN, L, Lx, Ly, Lz, dLm, ddL = 0, L_tot;
    std::vector<int> inserted(Nc, 0);

    memset(elem, 0, sizeof(elem));
    memset(side, 0, sizeof(side));
    memset(node, 0, sizeof(node));

    xmax = -GREAT;
    xmin = +GREAT;
    ymax = -GREAT;
    ymin = +GREAT;

    printf("Segments = %d\n", Fl);

    chain = (struct chai *)calloc(Fl + 1, sizeof(struct chai)); /* approximation */

    for (n = 0; n < Nc; n++)
    {
        xmax = max(xmax, point[n].x);
        ymax = max(ymax, point[n].y);
        xmin = min(xmin, point[n].x);
        ymin = min(ymin, point[n].y);
    }

    printf("xmin = %f   ymin = %f\n", xmin, ymin);
    printf("xmax = %f   ymax = %f\n", xmax, ymax);

    /*----------------------+
      counting the chains
     +----------------------*/
    chains = 0;
    chain[chains].s0 = 0;
    for (s = 0; s < Fl; s++)
    {
        point[segment[s].n0].inserted++;
        point[segment[s].n1].inserted++;

        segment[s].chain = chains;

        if (segment[s].n1 != segment[s + 1].n0)
        {
            chain[chains].s1 = s;
            chains++;
            chain[chains].s0 = s + 1;
        }
    }

    printf("Chains = %d\n", chains);

    /*-------------------------------------+
      counting the nodes on each segment
     +-------------------------------------*/
    for (s = 0; s < Fl; s++)
    {
        xO = point[segment[s].n0].x;
        yO = point[segment[s].n0].y;
        xN = point[segment[s].n1].x;
        yN = point[segment[s].n1].y;

        Lx = (xN - xO);
        Ly = (yN - yO);
        L = sqrt(Lx * Lx + Ly * Ly);

        if ((point[segment[s].n0].F + point[segment[s].n1].F > L) && (segment[s].n0 != segment[s].n1))
        {
            point[segment[s].n0].F = min(point[segment[s].n0].F, L);
            point[segment[s].n1].F = min(point[segment[s].n1].F, L);
        }
    }

    /*-------------------------------------+
      counting the nodes on each segment
     +-------------------------------------*/
    for (s = 0; s < Fl; s++)
    {
        xO = point[segment[s].n0].x;
        yO = point[segment[s].n0].y;
        xN = point[segment[s].n1].x;
        yN = point[segment[s].n1].y;

        Lx = (xN - xO);
        Ly = (yN - yO);
        L = sqrt(Lx * Lx + Ly * Ly);

        if (point[segment[s].n1].F + point[segment[s].n0].F <= L)
        {
            dLm = 0.5 * (point[segment[s].n0].F + point[segment[s].n1].F);
            segment[s].N = (int)ceil(L / dLm);
        }
        else
        {
            segment[s].N = 1;
        }
    }

    for (n = 0; n < chains; n++)
    {
        if (segment[chain[n].s0].n0 == segment[chain[n].s1].n1)
        {
            chain[n].type = CLOSED;
        }

        if (segment[chain[n].s0].n0 != segment[chain[n].s1].n1)
        {
            chain[n].type = OPEN;
        }

        if ((point[segment[chain[n].s0].n0].inserted == 1) && (point[segment[chain[n].s1].n1].inserted == 1))
        {
            chain[n].type = INSIDE;
        }
    }

    /*------------+
    |             |
    |  Inserting  |
    |             |
    +------------*/
    xt = 0.5 * (xmax + xmin);
    yt = 0.5 * (ymax + ymin);

    gab = max((xmax - xmin), (ymax - ymin));

    Nn = 3;
    node[2].x = xt;
    node[2].y = yt + 2.8 * gab;
    node[2].z = point[0].z;

    node[0].x = xt - 2.0 * gab;
    node[0].y = yt - 1.4 * gab;
    node[0].z = point[0].z;

    node[1].x = xt + 2.0 * gab;
    node[1].y = yt - 1.4 * gab;
    node[1].z = point[0].z;

    node[2].inserted = 2;
    node[1].inserted = 2;
    node[0].inserted = 2;

    node[2].next = 1;
    node[1].next = 0;
    node[0].next = 2;

    Ne = 1;
    elem[0].i = 0;
    elem[0].j = 1;
    elem[0].k = 2;
    elem[0].ei = -1;
    elem[0].ej = -1;
    elem[0].ek = -1;
    elem[0].si = 1;
    elem[0].sj = 2;
    elem[0].sk = 0;

    Ns = 3;
    side[0].c = 0;
    side[0].d = 1;
    side[0].a = 2;
    side[0].b = -1;

    side[1].c = 1;
    side[1].d = 2;
    side[1].a = 0;
    side[1].b = -1;

    side[2].c = 0;
    side[2].d = 2;
    side[2].a = -1;
    side[2].b = 1;

    side[0].ea = 0;
    side[0].eb = -1;

    side[1].ea = 0;
    side[1].eb = -1;

    side[2].ea = -1;
    side[2].eb = 0;

    for (n = 0; n < Nc; n++)
    {
        point[n].new_numb = OFF;
    }

    for (c = 0; c < chains; c++)
    {
        for (s = chain[c].s0; s <= chain[c].s1; s++)
        {
            xO = point[segment[s].n0].x;
            yO = point[segment[s].n0].y;
            zO = point[segment[s].n0].z;
            xN = point[segment[s].n1].x;
            yN = point[segment[s].n1].y;
            zN = point[segment[s].n1].z;

            /*===============
            *  first point  *
             ===============*/
            if (point[segment[s].n0].new_numb == OFF)
            {
                if (s == chain[c].s0)
                { /*  first segment in the chain */
                    insert_node(xO, yO, zO, OFF, OFF, OFF, point[segment[s].n0].mark, OFF, OFF);
                }
                else
                {
                    if (s == chain[c].s1 && segment[s].N == 1)
                    {
                        insert_node(xO, yO, zO, OFF, Nn - 1, segment[s - 1].mark, point[segment[s].n0].mark,
                                    segment[s].mark, point[segment[chain[c].s0].n0].new_numb);
                    }
                    else
                    {
                        insert_node(xO, yO, zO, OFF, Nn - 1, segment[s - 1].mark, point[segment[s].n0].mark, OFF, OFF);
                    }
                }

                node[Nn - 1].next = Nn; /* Nn-1 is index of inserted node */
                node[Nn - 1].chain = segment[s].chain;
                node[Nn - 1].F = point[segment[s].n0].F;
                point[segment[s].n0].new_numb = Nn - 1;
            }

            Lx = (xN - xO);
            Ly = (yN - yO);
            Lz = (zN - zO);
            L = sqrt(Lx * Lx + Ly * Ly);
            dLm = L / segment[s].N;

            if (point[segment[s].n0].F + point[segment[s].n1].F <= L)
            {
                if (point[segment[s].n0].F > point[segment[s].n1].F)
                {
                    M = -segment[s].N / 2;
                    ddL = (point[segment[s].n1].F - dLm) / M;
                }
                else
                {
                    M = +segment[s].N / 2;
                    ddL = (dLm - point[segment[s].n0].F) / M;
                }
            }

            /*=================
             *  middle points  *
             =================*/
            L_tot = 0;
            if (point[segment[s].n0].F + point[segment[s].n1].F <= L)
            {
                for (m = 1; m < abs(segment[s].N); m++)
                {
                    L_tot += (dLm - M * ddL);

                    if (point[segment[s].n0].F > point[segment[s].n1].F)
                    {
                        M++;
                        if (M == 0 && segment[s].N % 2 == 0)
                        {
                            M++;
                        }
                    }
                    else
                    {
                        M--;
                        if (M == 0 && segment[s].N % 2 == 0)
                        {
                            M--;
                        }
                    }

                    if (s == chain[c].s1 && m == (abs(segment[s].N) - 1))
                    {
                        insert_node(xO + Lx / L * L_tot, yO + Ly / L * L_tot, zO + Lz / L * L_tot, OFF, Nn - 1,
                                    segment[s].mark, segment[s].mark, segment[s].mark, point[segment[s].n1].new_numb);
                        node[Nn - 1].next = Nn;
                    }
                    else
                    {
                        if (m == 1)
                        {
                            insert_node(xO + Lx / L * L_tot, yO + Ly / L * L_tot, zO + Lz / L * L_tot, OFF,
                                        point[segment[s].n0].new_numb, segment[s].mark, segment[s].mark, OFF, OFF);
                            node[Nn - 1].next = Nn;
                        }
                        else
                        {
                            insert_node(xO + Lx / L * L_tot, yO + Ly / L * L_tot, zO + Lz / L * L_tot, OFF, Nn - 1,
                                        segment[s].mark, segment[s].mark, OFF, OFF);
                            node[Nn - 1].next = Nn;
                        }
                    }

                    node[Nn - 1].chain = segment[s].chain;
                    node[Nn - 1].F = 0.5 * (node[Nn - 2].F + (dLm - M * ddL));
                }
            }

            /*==============
             *  last point  * -> just for the inside chains
             ==============*/
            if ((point[segment[s].n1].new_numb == OFF) && (s == chain[c].s1))
            {
                insert_node(xN, yN, zN, OFF, Nn - 1, segment[s].mark, point[segment[s].n1].mark, OFF, OFF);
                node[Nn - 1].next = OFF;
                node[Nn - 1].chain = segment[s].chain;
                node[Nn - 1].F = point[segment[s].n1].F;
            }

            if (chain[c].type == CLOSED && s == chain[c].s1)
            {
                node[Nn - 1].next = point[segment[chain[c].s0].n0].new_numb;
            }

            if (chain[c].type == OPEN && s == chain[c].s1)
            {
                node[Nn - 1].next = OFF;
            }
        }
    }

    free(segment);

    return 0;
}
/*-load--------------------------------------------------------------------*/

static int insert_node_in_group(struct nod *nod, Ac3d::Object &group)
{
    /* find if node is already present in this group */
    for (size_t i = 0; i < group.vertices.size(); i++)
    {
        if ((group.vertices[i][0] == nod->x) && (group.vertices[i][1] == nod->y) && (group.vertices[i][2] == nod->z))
            return static_cast<int>(i);
    }

    /* insert new node */
    group.vertices.emplace_back(nod->x, nod->y, nod->z);

    return static_cast<int>(group.vertices.size() - 1);
}

static void insert_elem_in_group(struct ele *el, struct nod *nods)
{
    assert(el->i >= 0 && el->i < Nn);
    assert(el->j >= 0 && el->j < Nn);
    assert(el->k >= 0 && el->k < Nn);

    const double xmean = (nods[el->i].x + nods[el->j].x + nods[el->k].x) / 3.0;
    const double ymean = (nods[el->i].y + nods[el->j].y + nods[el->k].y) / 3.0;
    const int grIdx = (int)((xmean - XGroupOffset) / GroupSize) + XGroupNb * (int)((ymean - YGroupOffset) / GroupSize);

    assert(grIdx >= 0 && grIdx < Groups.size());

    Ac3d::Object &curGrp = Groups[grIdx];
    Ac3d::Surface surf;

    surf.surf = Ac3d::Surface::PolygonSingleSidedSmooth;
    surf.refs.resize(3);

    surf.refs[0].coords[0][0] = nods[el->i].x / TexSize;
    surf.refs[0].coords[0][1] = nods[el->i].y / TexSize;
    surf.refs[1].coords[0][0] = nods[el->j].x / TexSize;
    surf.refs[1].coords[0][1] = nods[el->j].y / TexSize;
    surf.refs[2].coords[0][0] = nods[el->k].x / TexSize;
    surf.refs[2].coords[0][1] = nods[el->k].y / TexSize;

    const size_t vertexCount = curGrp.vertices.size();
    surf.refs[0].index = insert_node_in_group(&(nods[el->i]), curGrp);
    surf.refs[1].index = insert_node_in_group(&(nods[el->j]), curGrp);
    surf.refs[2].index = insert_node_in_group(&(nods[el->k]), curGrp);

    /* A triangle two of whose corners are the same vertex (nodes at the same
       place), or with the same three vertices as one already written, isn't
       written (as TORCS's trackgen), nor the vertices only it added */
    const int a = surf.refs[0].index, b = surf.refs[1].index, c = surf.refs[2].index;
    bool keep = a != b && a != c && b != c;
    for (const Ac3d::Surface &other : curGrp.surfaces)
    {
        if (!keep)
        {
            break;
        }
        if (other.refs.size() != 3)
        {
            continue;
        }
        const int oa = other.refs[0].index, ob = other.refs[1].index, oc = other.refs[2].index;
        if ((a == oa || a == ob || a == oc) && (b == oa || b == ob || b == oc) && (c == oa || c == ob || c == oc))
        {
            keep = false;
        }
    }
    if (!keep)
    {
        curGrp.vertices.erase(curGrp.vertices.begin() + vertexCount, curGrp.vertices.end());
        return;
    }

    /* insert the surface */
    curGrp.surfaces.push_back(surf);
}

static void groups(void)
{
    int e, s, n, r_Nn = 0, r_Ns = 0, r_Ne = 0;

    struct nod *r_node;
    struct ele *r_elem;
    struct sid *r_side;

    r_node = (struct nod *)calloc(Nn, sizeof(struct nod));
    r_elem = (struct ele *)calloc(Ne, sizeof(struct ele));
    r_side = (struct sid *)calloc(Ns, sizeof(struct sid));
    if (r_side == nullptr)
    {
        fprintf(stderr, "Error: EasyMesh cannot allocate enough memory\n");
        return;
    }

    /* which of the new numbers have a node (see the triangles below) */
    std::vector<char> numbered(Nn, 0);
    for (n = 0; n < Nn; n++)
    {
        if (node[n].mark != OFF && node[n].new_numb != OFF)
        {
            numbered[node[n].new_numb] = 1;
            r_Nn++;
            r_node[node[n].new_numb].x = node[n].x;
            r_node[node[n].new_numb].y = node[n].y;
            if ((node[n].mark == 0) || (node[n].mark == 100000))
            {
                r_node[node[n].new_numb].z = GetElevation((tdble)node[n].x, (tdble)node[n].y, (tdble)node[n].z);
            }
            else
            {
                r_node[node[n].new_numb].z = node[n].z;
            }
            r_node[node[n].new_numb].mark = node[n].mark;
        }
    }

    for (e = 0; e < Ne; e++)
    {
        if (elem[e].mark != OFF && elem[e].new_numb != OFF)
        {
            /* a triangle with a corner that isn't a node that's written (switched
               off, or never numbered) would be written with that corner at (0, 0,
               0): it's reported, and its corners are its first written corner */
            const int corners[3] = {elem[e].i, elem[e].j, elem[e].k};
            int good = -1;
            bool bad = false;
            for (int corner : corners)
            {
                const int number = node[corner].new_numb;
                if (number < 0 || number >= Nn || !numbered[number])
                {
                    bad = true;
                }
                else if (good < 0)
                {
                    good = number;
                }
            }
            if (bad)
            {
                fprintf(stderr, "\nWarning: EasyMesh has a triangle with a corner that isn't in the mesh, at");
                for (int corner : corners)
                {
                    fprintf(stderr, " (%f, %f)", node[corner].x, node[corner].y);
                }
                fprintf(stderr, ": it's left out\n");
                if (good < 0)
                {
                    good = 0;
                }
            }
            r_Ne++;
            /* a bad triangle's corners all one (insert_elem_in_group leaves out a
               triangle two of whose corners are the same) */
            r_elem[elem[e].new_numb].i = bad ? good : node[elem[e].i].new_numb;
            r_elem[elem[e].new_numb].j = bad ? good : node[elem[e].j].new_numb;
            r_elem[elem[e].new_numb].k = bad ? good : node[elem[e].k].new_numb;
            r_elem[elem[e].new_numb].si = side[elem[e].si].new_numb;
            r_elem[elem[e].new_numb].sj = side[elem[e].sj].new_numb;
            r_elem[elem[e].new_numb].sk = side[elem[e].sk].new_numb;
            r_elem[elem[e].new_numb].xv = elem[e].xv;
            r_elem[elem[e].new_numb].yv = elem[e].yv;
            r_elem[elem[e].new_numb].material = elem[e].material;

            if (elem[e].ei != -1)
                r_elem[elem[e].new_numb].ei = elem[elem[e].ei].new_numb;
            else
                r_elem[elem[e].new_numb].ei = -1;

            if (elem[e].ej != -1)
                r_elem[elem[e].new_numb].ej = elem[elem[e].ej].new_numb;
            else
                r_elem[elem[e].new_numb].ej = -1;

            if (elem[e].ek != -1)
                r_elem[elem[e].new_numb].ek = elem[elem[e].ek].new_numb;
            else
                r_elem[elem[e].new_numb].ek = -1;
        }
    }

    for (s = 0; s < Ns; s++)
    {
        if (side[s].mark != OFF && side[s].new_numb != OFF)
        {
            r_Ns++;
            r_side[side[s].new_numb].c = node[side[s].c].new_numb;
            r_side[side[s].new_numb].d = node[side[s].d].new_numb;
            r_side[side[s].new_numb].mark = side[s].mark;

            if (side[s].a != OFF)
            {
                r_side[side[s].new_numb].a = node[side[s].a].new_numb;
                r_side[side[s].new_numb].ea = elem[side[s].ea].new_numb;
            }
            else
            {
                r_side[side[s].new_numb].a = OFF;
                r_side[side[s].new_numb].ea = OFF;
            }

            if (side[s].b != OFF)
            {
                r_side[side[s].new_numb].b = node[side[s].b].new_numb;
                r_side[side[s].new_numb].eb = elem[side[s].eb].new_numb;
            }
            else
            {
                r_side[side[s].new_numb].b = OFF;
                r_side[side[s].new_numb].eb = OFF;
            }
        }
    }

    if (r_Nn > 0 && GroupSize > 0.0f)
    {
        double xminMesh = r_node[0].x;
        double xmaxMesh = r_node[0].x;
        double yminMesh = r_node[0].y;
        double ymaxMesh = r_node[0].y;

        for (n = 1; n < r_Nn; n++)
        {
            xminMesh = xminMesh < r_node[n].x ? xminMesh : r_node[n].x;
            xmaxMesh = xmaxMesh > r_node[n].x ? xmaxMesh : r_node[n].x;
            yminMesh = yminMesh < r_node[n].y ? yminMesh : r_node[n].y;
            ymaxMesh = ymaxMesh > r_node[n].y ? ymaxMesh : r_node[n].y;
        }

        XGroupOffset = static_cast<float>(std::floor(xminMesh / GroupSize) * GroupSize);
        YGroupOffset = static_cast<float>(std::floor(yminMesh / GroupSize) * GroupSize);

        const int xGroupNb = static_cast<int>(std::floor((xmaxMesh - XGroupOffset) / GroupSize)) + 1;
        const int yGroupNb = static_cast<int>(std::floor((ymaxMesh - YGroupOffset) / GroupSize)) + 1;
        XGroupNb = xGroupNb;

        Groups.resize(static_cast<size_t>(xGroupNb) * static_cast<size_t>(yGroupNb));
    }

    for (e = 0; e < r_Ne; e++)
    {
        insert_elem_in_group(&(r_elem[e]), r_node);
    }
}
/*-groups--------------------------------------------------------------------*/

static void draw_ac(Ac3d &ac3d, const char *name)
{
    Ac3d::Object objectGroup("group", name);

    ac3d.addObject(objectGroup);

    for (size_t i = 0; i < Groups.size(); i++)
    {
        Ac3d::Object &curGrp = Groups[i];
        if (curGrp.surfaces.empty())
            continue;

        curGrp.type = "poly";
        curGrp.name = std::string(name) + std::to_string(i);
        if (curGrp.textures.empty())
            curGrp.textures.emplace_back(TexName);
        else
            curGrp.textures[0] = TexName;

        ac3d.addObject(curGrp);
        ac3d.stack.pop();
    }
    ac3d.stack.top()->flipAxes(false);
    ac3d.stack.pop();
}
/*-draw_ac--------------------------------------------------------------------*/

static void generate_mesh(void)
{
    printf("Load Chains\n");
    load();
    erase();
    int ugly = classify();

    do
    {
        new_node(ugly);
        ugly = classify();
        if (Nn > (MAX_NODES / 2 - 2))
        {
            break;
        }
        /* no node put: new_node() refused that element, and classify() goes on
           with another (each refusal is one element fewer, so this ends) */
    } while (ugly != OFF);
    reportSkipped();

    neighbours();
    relax();
    smooth();
    renum();
    fflush(stdout);
    materials();
    groups();
}

static int GetTrackOrientation(tTrack *track)
{
    tTrackSeg *seg;
    int i;
    tdble ang = 0;

    for (i = 0, seg = track->seg->next; i < track->nseg; i++, seg = seg->next)
    {
        switch (seg->type)
        {
        case TR_STR:
            break;
        case TR_LFT:
            ang += seg->arc;
            break;
        case TR_RGT:
            ang -= seg->arc;
            break;
        }
    }
    if (ang > 0)
    {
        return ANTICLOCKWISE;
    }
    return CLOCKWISE;
}

int getPointCount()
{
    return Nc;
}

void addPoint(double x, double y, double z, double F, int mark)
{
    point[Nc].x = x;
    point[Nc].y = y;
    point[Nc].z = z;
    point[Nc].F = F;
    point[Nc].mark = mark;
    Nc++;
}

void addSegment(int n0, int n1, int mark)
{
    segment[Fl].n0 = n0;
    segment[Fl].n1 = n1;
    segment[Fl].mark = mark;
    Fl++;
}

/** Make sure the boundary point array (point) can hold at least minimumCapacity
    points: it grows by points, at least doubling, and only the new entries are
    cleared.
    @param	capacity	the number of points point can hold, updated
    @param	minimumCapacity	the number of points it must hold
    @return	None.
*/
static void reserveBoundaryPoints(int &capacity, int minimumCapacity)
{
    if (minimumCapacity <= capacity)
    {
        return;
    }
    int newCapacity = capacity * 2;
    if (newCapacity < 1)
    {
        newCapacity = 1;
    }
    if (newCapacity < minimumCapacity)
    {
        newCapacity = minimumCapacity;
    }
    struct nod *resized = (struct nod *)realloc(point, newCapacity * sizeof(struct nod));
    if (resized == nullptr)
    {
        fprintf(stderr, "\nError: EasyMesh is out of memory for %d boundary points\n", newCapacity);
        exit(1);
    }
    point = resized;
    memset(&point[capacity], 0, (newCapacity - capacity) * sizeof(struct nod));
    capacity = newCapacity;
}

#define ADD_POINT(_x, _y, _z, _F, _mark)                    \
    do                                                      \
    {                                                       \
        reserveBoundaryPoints(maxVert, nbvert + 1);         \
        point[nbvert].x = _x;                               \
        point[nbvert].y = _y;                               \
        point[nbvert].z = _z;                               \
        point[nbvert].F = _F;                               \
        point[nbvert].mark = _mark;                         \
        nbvert++;                                           \
    } while (0)

/** Generate the terrain mesh.
    @param	rightside	1 if use the right side
                0 if use the left side
    @param	reverse		1 if reverse the points order
                0 if keep the track order
    @param	exterior	1 if it is the exterior
                0 if it is the interior
    @param
    @return	None.
*/
static void GenerateMesh(tTrack *Track, bool rightside, bool reverse, bool exterior, bool useBorder)
{
    bool startNeeded;
    int i, j, nbvert, maxVert;
    tdble ts, step, anz;
    tTrackSeg *seg;
    tTrackSeg *mseg;
    tTrkLocPos trkpos;
    tdble x, y;
    // tdble 	radiusr, radiusl; // Never used
    struct nod *point2;
    int nb_relief_vtx, nb_relief_seg;

    printf("GenerateMesh: ");
    if (rightside)
    {
        printf("right, ");
    }
    else
    {
        printf("left, ");
    }
    if (reverse)
    {
        printf("reverse order, ");
    }
    else
    {
        printf("normal order, ");
    }
    if (exterior)
    {
        printf("exterior\n");
    }
    else
    {
        printf("interior\n");
    }

    CountRelief(!exterior, &nb_relief_vtx, &nb_relief_seg);

    printf("Relief: %d vtx, %d seg\n", nb_relief_vtx, nb_relief_seg);

    /* Estimation of the number of points (maxVert counts points, not bytes) */
    maxVert = (int)(Track->length) + nb_relief_vtx;
    if (maxVert < 1)
    {
        maxVert = 1;
    }
    point = (struct nod *)calloc(maxVert, sizeof(struct nod));

    if (rightside)
    {
        nbvert = 0;

        if (exterior && !reverse && useBorder)
        {
            ADD_POINT(-Margin, -Margin, ExtHeight, GridStep, 100000);
            ADD_POINT(Track->max.x + Margin, -Margin, ExtHeight, GridStep, 100000);
            ADD_POINT(Track->max.x + Margin, Track->max.y + Margin, ExtHeight, GridStep, 100000);
            ADD_POINT(-Margin, Track->max.y + Margin, ExtHeight, GridStep, 100000);
        }

        /* Right side */
        startNeeded = true;
        for (i = 0, mseg = Track->seg->next; i < Track->nseg; i++, mseg = mseg->next)
        {
            // check if barrier exists
            if (mseg->barrier[TR_SIDE_RGT]->style == TR_NO_BARRIER)
                continue;

            // Find last side segment
            seg = mseg;
            while (seg->rside)
                seg = seg->rside;

            // find previous last side segment
            tTrackSeg *prevSide = mseg->prev;
            while (prevSide->rside)
                prevSide = prevSide->rside;

            if (std::fabs(seg->vertex[TR_SR].x - prevSide->vertex[TR_ER].x) > 0.001 ||
                std::fabs(seg->vertex[TR_SR].y - prevSide->vertex[TR_ER].y) > 0.001)
            {
                startNeeded = true;
            }

            if (startNeeded)
            {
                ADD_POINT(seg->vertex[TR_SR].x, seg->vertex[TR_SR].y, seg->vertex[TR_SR].z, GridStep, i + 1);
            }
            switch (seg->type)
            {
            case TR_STR:
                ts = TrackStep;
                trkpos.seg = seg;
                while (ts < seg->length)
                {
                    trkpos.toStart = ts;
                    trkpos.toRight = 0;
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    ADD_POINT(x, y, RtTrackHeightL(&trkpos), GridStep, i + 1);
                    ts += TrackStep;
                }
                break;
            case TR_LFT:
                step = TrackStep / (mseg->radiusr);
                anz = seg->angle[TR_ZS] + step;
                ts = step;
                // radiusr = seg->radiusr; // Never used
                trkpos.seg = seg;
                trkpos.toRight = 0;
                while (anz < seg->angle[TR_ZE])
                {
                    trkpos.toStart = ts;
                    /* right */
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    ADD_POINT(x, y, RtTrackHeightL(&trkpos), GridStep, i + 1);
                    ts += step;
                    anz += step;
                }
                break;
            case TR_RGT:
                step = TrackStep / (mseg->radiusl);
                anz = seg->angle[TR_ZS] - step;
                ts = step;
                // radiusr = seg->radiusr; // Never used
                trkpos.seg = seg;
                trkpos.toRight = 0;
                while (anz > seg->angle[TR_ZE])
                {
                    trkpos.toStart = ts;
                    /* right */
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    ADD_POINT(x, y, RtTrackHeightL(&trkpos), GridStep, i + 1);
                    ts += step;
                    anz -= step;
                }
                break;
            }
            if (i != (Track->nseg - 1))
            {
                ADD_POINT(seg->vertex[TR_ER].x, seg->vertex[TR_ER].y, seg->vertex[TR_ER].z, GridStep, i + 1);
                startNeeded = false;
            }
        }

        if (exterior && reverse && useBorder)
        {
            ADD_POINT(-Margin, Track->max.y + Margin, ExtHeight, GridStep, 100000);
            ADD_POINT(Track->max.x + Margin, Track->max.y + Margin, ExtHeight, GridStep, 100000);
            ADD_POINT(Track->max.x + Margin, -Margin, ExtHeight, GridStep, 100000);
            ADD_POINT(-Margin, -Margin, ExtHeight, GridStep, 100000);
        }
    }
    else
    {
        nbvert = 0;

        if (exterior && !reverse && useBorder)
        {
            ADD_POINT(-Margin, -Margin, ExtHeight, GridStep, 100000);
            ADD_POINT(Track->max.x + Margin, -Margin, ExtHeight, GridStep, 100000);
            ADD_POINT(Track->max.x + Margin, Track->max.y + Margin, ExtHeight, GridStep, 100000);
            ADD_POINT(-Margin, Track->max.y + Margin, ExtHeight, GridStep, 100000);
        }

        /* Left Side */
        startNeeded = true;
        for (i = 0, mseg = Track->seg->next; i < Track->nseg; i++, mseg = mseg->next)
        {
            // check if barrier exists
            if (mseg->barrier[TR_SIDE_LFT]->style == TR_NO_BARRIER)
                continue;

            // Find last side segment
            seg = mseg;
            while (seg->lside)
                seg = seg->lside;

            // find previous last side segment
            tTrackSeg *prevSide = mseg->prev;
            while (prevSide->lside)
                prevSide = prevSide->lside;

            if (std::fabs(seg->vertex[TR_SL].x - prevSide->vertex[TR_EL].x) > 0.001 ||
                std::fabs(seg->vertex[TR_SL].y - prevSide->vertex[TR_EL].y) > 0.001)
            {
                startNeeded = true;
            }

            if (startNeeded)
            {
                ADD_POINT(seg->vertex[TR_SL].x, seg->vertex[TR_SL].y, seg->vertex[TR_SL].z, GridStep, i + 1);
            }

            switch (seg->type)
            {
            case TR_STR:
                ts = TrackStep;
                trkpos.seg = seg;
                while (ts < seg->length)
                {
                    trkpos.toStart = ts;
                    trkpos.toRight = RtTrackGetWidth(seg, ts);
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    ADD_POINT(x, y, RtTrackHeightL(&trkpos), GridStep, i + 1);
                    ts += TrackStep;
                }
                break;
            case TR_LFT:
                step = TrackStep / (mseg->radiusr);
                anz = seg->angle[TR_ZS] + step;
                ts = step;
                // radiusl = seg->radiusl; // Never used
                trkpos.seg = seg;
                while (anz < seg->angle[TR_ZE])
                {
                    trkpos.toStart = ts;
                    trkpos.toRight = RtTrackGetWidth(seg, ts);
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    /* left */
                    ADD_POINT(x, y, RtTrackHeightL(&trkpos), GridStep, i + 1);
                    ts += step;
                    anz += step;
                }
                break;
            case TR_RGT:
                step = TrackStep / (mseg->radiusl);
                anz = seg->angle[TR_ZS] - step;
                ts = step;
                // radiusl = seg->radiusl; // Never used
                trkpos.seg = seg;
                while (anz > seg->angle[TR_ZE])
                {
                    trkpos.toStart = ts;
                    trkpos.toRight = RtTrackGetWidth(seg, ts);
                    RtTrackLocal2Global(&trkpos, &x, &y, TR_TORIGHT);
                    /* left */
                    ADD_POINT(x, y, RtTrackHeightL(&trkpos), GridStep, i + 1);
                    ts += step;
                    anz -= step;
                }
                break;
            }
            if (i != (Track->nseg - 1))
            {
                ADD_POINT(seg->vertex[TR_EL].x, seg->vertex[TR_EL].y, seg->vertex[TR_EL].z, GridStep, i + 1);
                startNeeded = false;
            }
        }

        if (exterior && reverse && useBorder)
        {
            ADD_POINT(-Margin, Track->max.y + Margin, ExtHeight, GridStep, 100000);
            ADD_POINT(Track->max.x + Margin, Track->max.y + Margin, ExtHeight, GridStep, 100000);
            ADD_POINT(Track->max.x + Margin, -Margin, ExtHeight, GridStep, 100000);
            ADD_POINT(-Margin, -Margin, ExtHeight, GridStep, 100000);
        }
    }

    Nc = nbvert;
    /* room for the relief's points, which GenRelief() adds after the boundary's
       (addPoint), as the reversed array below has */
    reserveBoundaryPoints(maxVert, Nc + 1 + nb_relief_vtx);
    segment = (struct seg *)calloc(Nc + 1 + nb_relief_seg, sizeof(struct seg));
    segment[Nc].n0 = -1;
    segment[Nc].n1 = -1;

    if (reverse)
    {
        /* reverse order */
        point2 = (struct nod *)calloc(Nc + 1 + nb_relief_vtx, sizeof(struct nod));
        for (i = 0; i < Nc; i++)
        {
            memcpy(&(point2[i]), &(point[Nc - i - 1]), sizeof(struct nod));
        }
        free(point);
        point = point2;
    }

    Fl = 0;
    if (exterior && !useBorder)
    {
        GenRelief(false);
    }
    if (exterior && useBorder)
    {
        segment[0].n0 = 0;
        segment[0].n1 = 1;
        segment[0].mark = 100000;
        segment[1].n0 = 1;
        segment[1].n1 = 2;
        segment[1].mark = 100000;
        segment[2].n0 = 2;
        segment[2].n1 = 3;
        segment[2].mark = 100000;
        segment[3].n0 = 3;
        segment[3].n1 = 0;
        segment[3].mark = 100000;

        i = 0;
        j = 0;
        do
        {
            segment[j + 4].n0 = i + 4;
            i = (i + 1) % (Nc - 4);
            segment[j + 4].n1 = i + 4;
            segment[j + 4].mark = 2;
            j++;
        } while (i != 0);
    }
    else
    {
        i = 0;
        j = Fl;
        do
        {
            segment[j].n0 = i;
            i = (i + 1) % nbvert;
            segment[j].n1 = i;
            segment[j].mark = 1;
            j++;
        } while (i != 0);
        Fl = j;
    }
    if (exterior)
    {
        if (useBorder)
        {
            Fl = Nc;
            GenRelief(false);
        }
    }
    else
    {
        Fl = Nc;
        GenRelief(true);
    }
    segment[Fl].n0 = -1;
    segment[Fl].n1 = -1;
    generate_mesh();
}

void GenerateTerrain(tTrack *track, void *TrackHandle, const std::string &outfile, Ac3d &allAc3d, bool all, int noElevation,
                     bool useBorder)
{
    TrackStep = GfParmGetNum(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_TSTEP, nullptr, DEFAULT_TRACK_STEP);
    GfOut("Track step: %.2f\n", TrackStep);
    Margin = GfParmGetNum(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_BMARGIN, nullptr, DEFAULT_BORDER_MARGIN);
    GridStep = GfParmGetNum(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_BSTEP, nullptr, DEFAULT_BORDER_STEP);
    ExtHeight = GfParmGetNum(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_BHEIGHT, nullptr, DEFAULT_BORDER_HEIGHT);
    GfOut("Border margin: %.2f    step: %.2f    height: %.2f\n", Margin, GridStep, ExtHeight);

    GroupSize = GfParmGetNum(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_GRPSZ, nullptr, DEFAULT_GROUP_SIZE);
    XGroupOffset = track->min.x - Margin;
    YGroupOffset = track->min.y - Margin;

    XGroupNb = (int)((track->max.x + Margin - (track->min.x - Margin)) / GroupSize) + 1;

    const int GroupNb = XGroupNb * ((int)((track->max.y + Margin - (track->min.y - Margin)) / GroupSize) + 1);

    Groups.resize(GroupNb);

    const char *mat = GfParmGetStr(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_SURF, DEFAULT_SURFACE);
    if (track->version < 4)
    {
        sprintf(buf, "%s/%s/%s", TRK_SECT_SURFACES, TRK_LST_SURF, mat);
    }
    else
    {
        sprintf(buf, "%s/%s", TRK_SECT_SURFACES, mat);
    }
    TexName = GfParmGetStr(TrackHandle, buf, TRK_ATT_TEXTURE, "grass.png");
    TexSize = GfParmGetNum(TrackHandle, buf, TRK_ATT_TEXSIZE, nullptr, 20.0f);
    TexRand = GfParmGetNum(TrackHandle, buf, TRK_ATT_SURFRAND, nullptr, (tdble)(TexSize / 10.0));

    std::string inputPath(track->filename);
    inputPath.resize(inputPath.find_last_of("/"));

    std::string FileName = GfParmGetStr(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_RELIEF, "");
    if (!FileName.empty())
    {
        std::string reliefFile = inputPath + "/" + FileName;
        LoadRelief(track, TrackHandle, reliefFile);
    }
    if (noElevation == -1)
    {
        FileName = GfParmGetStr(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_ELEVATION, "");
        if (!FileName.empty())
        {
            snprintf(buf, sizeof(buf), "%s/%s", inputPath.c_str(), FileName.c_str());
            LoadElevation(track, TrackHandle, buf);
        }
    }

    const bool hasCur = !outfile.empty();
    Ac3d curAc3d;
    curAc3d.addDefaultMaterial();

    // check if we should use the relief border
    const std::string reliefBorder = GfParmGetStr(TrackHandle, TRK_SECT_TERRAIN, TRK_ATT_RELIEF_BORDER, "no");

    if (reliefBorder == "yes")
        useBorder = false;

    if (GetTrackOrientation(track) == CLOCKWISE)
    {
        GenerateMesh(track, true /* right */, true /* reverse */, false /* interior */, useBorder);
        GenerateMesh(track, false /* left */, false /* normal */, true /* exterior */, useBorder);
    }
    else
    {
        GenerateMesh(track, false /* left */, false /* normal */, false /* interior */, useBorder);
        GenerateMesh(track, true /* right */, true /* reverse */, true /* exterior */, useBorder);
    }

    if (hasCur)
        draw_ac(curAc3d, "TERR");

    if (all)
        draw_ac(allAc3d, "TERR");

    if (hasCur)
        curAc3d.writeFile(outfile, false);
}
