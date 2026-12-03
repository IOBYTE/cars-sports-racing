/***************************************************************************

    file                 : wheel.cpp
    created              : Sun Mar 19 00:09:06 CET 2000
    copyright            : (C) 2000 by Eric Espie
    email                : torcs@free.fr
    version              : $Id: wheel.cpp 4983 2012-10-07 13:53:17Z pouillot $

 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include <tgf.h>
#include "sim.h"

const char *WheelSect[4];
static const char *WheelSect1[4] = {SECT_FRNTRGTWHEEL, SECT_FRNTLFTWHEEL, SECT_REARRGTWHEEL, SECT_REARLFTWHEEL};
static const char *WheelSect2[4] = {SECT_FRNTRGTWHEEL1, SECT_FRNTLFTWHEEL1, SECT_REARRGTWHEEL1, SECT_REARLFTWHEEL1};
static const char *WheelSect3[4] = {SECT_FRNTRGTWHEEL2, SECT_FRNTLFTWHEEL2, SECT_REARRGTWHEEL2, SECT_REARLFTWHEEL2};
const char *SuspSect[4];
static const char *SuspSect1[4] = {SECT_FRNTRGTSUSP, SECT_FRNTLFTSUSP, SECT_REARRGTSUSP, SECT_REARLFTSUSP};
static const char *SuspSect2[4] = {SECT_FRNTRGTSUSP1, SECT_FRNTLFTSUSP1, SECT_REARRGTSUSP1, SECT_REARLFTSUSP1};
static const char *SuspSect3[4] = {SECT_FRNTRGTSUSP2, SECT_FRNTLFTSUSP2, SECT_REARRGTSUSP2, SECT_REARLFTSUSP2};
static const char *BrkSect[4] = {SECT_FRNTRGTBRAKE, SECT_FRNTLFTBRAKE, SECT_REARRGTBRAKE, SECT_REARLFTBRAKE};

void SimWheelConfig(tCar *car, int index)
{
    void *hdle = car->params;
    char		path[256];
    tCarElt *carElt = car->carElt;
    tWheel *wheel = &(car->wheel[index]);
    tdble rimdiam, tirewidth, tireratio, tireheight, patchLen;
    tdble Ca, RFactor, EFactor;
    tCarSetupItem *setupToe = &(car->carElt->setup.toe[index]);
    tCarSetupItem *setupCamber = &(car->carElt->setup.camber[index]);
    tCarSetupItem *setupPressure = &(car->carElt->setup.tirePressure[index]);
    tCarSetupItem *setupOpLoad = &(car->carElt->setup.tireOpLoad[index]);
    tCarSetupItem *setupCompound = &(car->carElt->setup.tireCompound);

    if(car->carElt->_options.option_tires == 0)
        WheelSect[index] = WheelSect1[index];
    else if(car->carElt->_options.option_tires == 1)
        WheelSect[index] = WheelSect2[index];
    else if(car->carElt->_options.option_tires == 2)
        WheelSect[index] = WheelSect3[index];

    /* Note: ride height is already read in SimAxleConfig() */
    setupToe->desired_value = setupToe->min = setupToe->max = 0.0f;
    GfParmGetNumWithLimits(hdle, WheelSect[index], PRM_TOE, (char*)NULL, &(setupToe->desired_value), &(setupToe->min), &(setupToe->max));
    setupToe->changed = true;
    setupToe->stepsize = (tdble) DEG2RAD(0.1);

    setupCamber->desired_value = setupCamber->min = setupCamber->max = 0.0f;
    GfParmGetNumWithLimits(hdle, WheelSect[index], PRM_CAMBER, (char*)NULL, &(setupCamber->desired_value), &(setupCamber->min), &(setupCamber->max));
    setupCamber->changed = true;
    setupCamber->stepsize = (tdble) DEG2RAD(0.1);

    setupPressure->desired_value = setupPressure->min = setupPressure->max = 275600;
    GfParmGetNumWithLimits(hdle, WheelSect[index], PRM_PRESSURE, (char*)NULL, &(setupPressure->desired_value), &(setupPressure->min), &(setupPressure->max));
    setupPressure->changed = true;
    setupPressure->stepsize = 10000;
    GfLogDebug(" # Car pressure tire simu = %.2f\n", setupPressure->desired_value);

    setupOpLoad->desired_value = setupOpLoad->min = setupOpLoad->max = wheel->weight0 * 1.2f;
    GfParmGetNumWithLimits(hdle, WheelSect[index], PRM_OPLOAD, (char*)NULL, &(setupOpLoad->desired_value), &(setupOpLoad->min), &(setupOpLoad->max));
    setupOpLoad->changed = true;
    setupOpLoad->stepsize = 100;

    setupCompound->desired_value = setupCompound->min = setupCompound->max = 5;
    GfParmGetNumWithLimits(hdle, SECT_TIRESET, PRM_COMPOUNDS_SET, (char*)NULL, &(setupCompound->desired_value), &(setupCompound->min), &(setupCompound->max));
    setupCompound->changed = true;
    setupCompound->stepsize = 1;

    // Additional parameters for the tire wear model
    wheel->treadThinkness	= GfParmGetNum(hdle, WheelSect[index], PRM_TREADTHICKNESS, (char*)NULL, 0.005f);		// default 5 [mm]
    tdble rimmass = GfParmGetNum(hdle, WheelSect[index], PRM_RIMMASS, (char*)NULL, 7.0f);							// default 7 [kg]
    wheel->hysteresisFactor = GfParmGetNum(hdle, WheelSect[index], PRM_HYSTERESIS, (char*)NULL, 1.0f);				// default 1.0 [-]
    wheel->wearFactor = GfParmGetNum(hdle, WheelSect[index], PRM_WEAR, (char*)NULL, 1.0f);

    if (car->features & FEAT_COMPOUNDS)
    {
        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_SOFT);
        wheel->hysteresisFactorC[1] = GfParmGetNum(hdle, path, PRM_HYSTERESIS, (char*)NULL, wheel->hysteresisFactor);
        wheel->wearFactorC[1] = GfParmGetNum(hdle, path, PRM_WEAR, (char*)NULL, wheel->wearFactor);

        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_MEDIUM);
        wheel->hysteresisFactorC[2] = GfParmGetNum(hdle, path, PRM_HYSTERESIS, (char*)NULL, wheel->hysteresisFactor);
        wheel->wearFactorC[2] = GfParmGetNum(hdle, path, PRM_WEAR, (char*)NULL, wheel->wearFactor);

        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_HARD);
        wheel->hysteresisFactorC[3] = GfParmGetNum(hdle, path, PRM_HYSTERESIS, (char*)NULL, wheel->hysteresisFactor);
        wheel->wearFactorC[3] = GfParmGetNum(hdle, path, PRM_WEAR, (char*)NULL, wheel->wearFactor);

        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_WET);
        wheel->hysteresisFactorC[4] = GfParmGetNum(hdle, path, PRM_HYSTERESIS, (char*)NULL, wheel->hysteresisFactor);
        wheel->wearFactorC[4] = GfParmGetNum(hdle, path, PRM_WEAR, (char*)NULL, wheel->wearFactor);

        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_EXTREM_WET);
        wheel->hysteresisFactorC[5] = GfParmGetNum(hdle, path, PRM_HYSTERESIS, (char*)NULL, wheel->hysteresisFactor);
        wheel->wearFactorC[5] = GfParmGetNum(hdle, path, PRM_WEAR, (char*)NULL, wheel->wearFactor);

        if (SimRain < 1)
        {
            wheel->hysteresisFactorC[4] *= 1.5;
            wheel->hysteresisFactorC[5] *= 2.0;
            wheel->wearFactorC[4] *= 3.5;
            wheel->wearFactorC[5] *= 4.5;
            GfLogDebug("# Simu wear factor compound with no rain wet = %.4f - extreme wet = %.4f\n",
                                  wheel->wearFactorC[4], wheel->wearFactorC[5]);
        }
    }

    rimdiam               = GfParmGetNum(hdle, WheelSect[index], PRM_RIMDIAM, (char*)NULL, 0.33f);
    tirewidth             = GfParmGetNum(hdle, WheelSect[index], PRM_TIREWIDTH, (char*)NULL, 0.145f);
    tireheight            = GfParmGetNum(hdle, WheelSect[index], PRM_TIREHEIGHT, (char*)NULL, -1.0f);
    tireratio             = GfParmGetNum(hdle, WheelSect[index], PRM_TIRERATIO, (char*)NULL, 0.75f);
    wheel->mu             = GfParmGetNum(hdle, WheelSect[index], PRM_MU, (char*)NULL, 1.0f);
    GfLogDebug("# Simu Wheel(%i) mu = %.2f\n", index, wheel->mu);

    if ((car->features & FEAT_COMPOUNDS) /*&& car->options->compounds*/)
    {
        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_SOFT);
        wheel->muC[1] = GfParmGetNum(hdle, path, PRM_MU, (char*)NULL, wheel->mu);
        GfLogDebug("Mu in simuV5 soft = %.3f\n", wheel->muC[1]);

        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_MEDIUM);
        wheel->muC[2] = GfParmGetNum(hdle, path, PRM_MU, (char*)NULL, wheel->mu);
        GfLogDebug("Mu in simuV5 medium = %.3f\n", wheel->muC[1]);

        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_HARD);
        wheel->muC[3] = GfParmGetNum(hdle, path, PRM_MU, (char*)NULL, wheel->mu);
        GfLogDebug("Mu in simuV5 hard = %.3f\n", wheel->muC[1]);

        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_WET);
        wheel->muC[4] = GfParmGetNum(hdle, path, PRM_MU, (char*)NULL, wheel->mu);
        GfLogDebug("Mu in simuV5 wet = %.3f\n", wheel->muC[1]);

        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_EXTREM_WET);
        wheel->muC[5] = GfParmGetNum(hdle, path, PRM_MU, (char*)NULL, wheel->mu);
        GfLogDebug("# Simu MU compound soft = %.3f - medium = %.3f - hard = %.3f - wet = %.3f - extreme wet = %.3f\n",
                  wheel->muC[1], wheel->muC[2], wheel->muC[3], wheel->muC[4], wheel->muC[5]);

        if(SimRain < 1)
        {
            wheel->muC[4] -= 0.2;
            wheel->muC[5] -= 0.3;
            GfLogDebug("# Simu MU compound with no rain wet = %.3f - extreme wet = %.3f\n",
                      wheel->muC[4], wheel->muC[5]);
        }

        if(SimRain > 0)
        {
            wheel->muC[1] = 1.0;
            wheel->muC[2] = 1.0;
            wheel->muC[3] -= 0.2;
        }
    }

    wheel->I              = GfParmGetNum(hdle, WheelSect[index], PRM_INERTIA, (char*)NULL, 1.5f);
    //BUG: the next line should go after SimBrakeConfig to have an effect
    wheel->I += wheel->brake.I; // add brake inertia
    wheel->staticPos.y    = GfParmGetNum(hdle, WheelSect[index], PRM_YPOS, (char*)NULL, 0.0f);
    Ca                    = GfParmGetNum(hdle, WheelSect[index], PRM_CA, (char*)NULL, 30.0f);
    RFactor               = GfParmGetNum(hdle, WheelSect[index], PRM_RFACTOR, (char*)NULL, 0.8f);
    EFactor               = GfParmGetNum(hdle, WheelSect[index], PRM_EFACTOR, (char*)NULL, 0.7f);
    wheel->lfMax          = GfParmGetNum(hdle, WheelSect[index], PRM_LOADFMAX, (char*)NULL, 1.6f);
    wheel->lfMin          = GfParmGetNum(hdle, WheelSect[index], PRM_LOADFMIN, (char*)NULL, 0.8f);
    wheel->AlignTqFactor  = GfParmGetNum(hdle, WheelSect[index], PRM_ALIGNTQFACTOR, (char*)NULL, 0.6f);
    wheel->caster         = GfParmGetNum(hdle, WheelSect[index], PRM_CASTER, (char*)NULL, 0.0f);
    wheel->mass           = GfParmGetNum(hdle, WheelSect[index], PRM_MASS, (char*)NULL, 20.0f);

    wheel->lfMin = MIN(0.9f, wheel->lfMin);
    wheel->lfMax = MAX(1.1f, wheel->lfMax);

    if (wheel->AlignTqFactor < 0.1f )
    {
        wheel->AlignTqFactor = 0.1f;
    }

    // within what a car's steering can have: tan() grows without bound toward 90 degrees
    wheel->caster = MIN((tdble)(30.0 * PI / 180.0), MAX((tdble)(-30.0 * PI / 180.0), wheel->caster));

    // Absolute pressure of cold tire.
    wheel->pressure = MIN(setupPressure->max, MAX(setupPressure->min, setupPressure->desired_value));
    wheel->currentPressure	= wheel->pressure; //MIN(setupPressure->max, MAX(setupPressure->min, setupPressure->desired_value));

    if (car->features & FEAT_COMPOUNDS && !car->options->compounds)
    {
        wheel->tireSet = 1;
        wheel->mu = wheel->muC[wheel->tireSet];
        wheel->hysteresisFactor = wheel->hysteresisFactorC[wheel->tireSet];
        wheel->wearFactor = wheel->wearFactorC[wheel->tireSet];
    }
    else if (car->features & FEAT_COMPOUNDS && car->options->compounds)
    {
        wheel->tireSet = MIN(setupCompound->max, MAX(setupCompound->min, setupCompound->desired_value));
        wheel->mu = wheel->muC[wheel->tireSet];
        wheel->hysteresisFactor = wheel->hysteresisFactorC[wheel->tireSet];
        wheel->wearFactor = wheel->wearFactorC[wheel->tireSet];
    }

    RFactor = MIN(1.0f, RFactor);
    RFactor = MAX(0.1f, RFactor);
    EFactor = MIN(1.0f, EFactor);

    if (tireheight > 0.0)
        wheel->radius = rimdiam / 2.0f + tireheight;
    else
        wheel->radius = rimdiam / 2.0f + tirewidth * tireratio;

    // the steering axis, leaning back by the caster through the wheel's center,
    // meets the ground this far ahead of the contact patch
    wheel->casterTrail = wheel->radius * tan(wheel->caster);

    patchLen = wheel->weight0 / (tirewidth * wheel->pressure);
    wheel->tireSpringRate = wheel->weight0 / (wheel->radius * (1.0f - cos(asin(patchLen / (2.0f * wheel->radius)))));
    wheel->relPos.x = wheel->staticPos.x = car->axle[index/2].xpos;
    wheel->relPos.y = wheel->staticPos.y;
    /* BUG? susp.spring.x0 is still 0 here, maybe move after SimSuspReConfig in SimWheelReConfig? */
    wheel->relPos.z = wheel->radius - wheel->susp.spring.x0;
    wheel->relPos.ay = wheel->relPos.az = 0.0f;
    wheel->steer = 0.0f;

    /* temperature and degradation */
    wheel->Tinit = GfParmGetNum(hdle, WheelSect[index], PRM_INITTEMP, (char*)NULL, Tair);
    wheel->treadDepth = 1.0;
    wheel->Tideal = GfParmGetNum(hdle, WheelSect[index], PRM_IDEALTEMP, (char*)NULL, 350.0f);

    if ((car->features & FEAT_COMPOUNDS) /*&& car->options->compounds*/)
    {
        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_SOFT);
        wheel->TinitC[1] = GfParmGetNum(hdle, path, PRM_INITTEMP, (char*)NULL, wheel->Tinit);
        wheel->TidealC[1] = GfParmGetNum(hdle, path, PRM_IDEALTEMP, (char*)NULL, wheel->Tideal);

        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_MEDIUM);
        wheel->TinitC[2] = GfParmGetNum(hdle, path, PRM_INITTEMP, (char*)NULL, wheel->Tinit);
        wheel->TidealC[2] = GfParmGetNum(hdle, path, PRM_IDEALTEMP, (char*)NULL, wheel->Tideal);

        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_HARD);
        wheel->TinitC[3] = GfParmGetNum(hdle, path, PRM_INITTEMP, (char*)NULL, wheel->Tinit);
        wheel->TidealC[3] = GfParmGetNum(hdle, path, PRM_IDEALTEMP, (char*)NULL, wheel->Tideal);

        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_WET);
        wheel->TinitC[4] = GfParmGetNum(hdle, path, PRM_INITTEMP, (char*)NULL, wheel->Tinit);
        wheel->TidealC[4] = GfParmGetNum(hdle, path, PRM_IDEALTEMP, (char*)NULL, wheel->Tideal);

        sprintf(path, "%s/%s/%s", WheelSect[index], SECT_COMPOUNDS, SECT_EXTREM_WET);
        wheel->TinitC[5] = GfParmGetNum(hdle, path, PRM_INITTEMP, (char*)NULL, wheel->Tinit);
        wheel->TidealC[5] = GfParmGetNum(hdle, path, PRM_IDEALTEMP, (char*)NULL, wheel->Tideal);
        GfLogDebug("# Simu Optimal temperature compound soft = %.3f - medium = %.3f - hard = %.3f - wet = %.3f - extreme wet = %.3f\n",
                  K2C(wheel->TidealC[1]), K2C(wheel->TidealC[2]), K2C(wheel->TidealC[3]), K2C(wheel->TidealC[4]), K2C(wheel->TidealC[5]));

        wheel->Tinit = wheel->TinitC[wheel->tireSet];
        wheel->Tideal = wheel->TidealC[wheel->tireSet];
    }

    if (car->options->tyre_temperature)
    {
        wheel->Ttire = wheel->Tinit;
    }
    else
    {
        wheel->Ttire = wheel->Tideal;
    }

    //wheel->heatingm -=SimRain;
    const tdble rubberDensity = 930.0f;	// Density of Rubber (NR) in [kg/m^3].
    wheel->treadMass = (2.0f * wheel->radius - wheel->treadThinkness) * PI *
            tirewidth*wheel->treadThinkness * rubberDensity;
    wheel->baseMass = wheel->mass - wheel->treadMass - rimmass;

    if (wheel->baseMass < 0.0f)
    {
        wheel->baseMass = 3.0f;
        GfError("Wheel mass minus tire tread mass minus rim mass is smaller than 0.0kg, setting it to 3.0 kg");
    }

    // Surface area for convection model
    tdble innerRadius = rimdiam / 2.0f;
    tdble tireSideArea = PI*(wheel->radius*wheel->radius - innerRadius*innerRadius);
    wheel->tireConvectionSurface = 2.0f*(PI*tirewidth*wheel->radius + tireSideArea);

    // Mass of gas in the tire m=P*V/(R*T)
    tdble temperature = Tair;                   // Kelvin
    tdble volume = tireSideArea*tirewidth;		// meter*meter*meter
    tdble nitrogenR = 296.8f;					// Joule/(kg*Kelvin), N2

    wheel->tireGasMass = (wheel->pressure * volume) / (nitrogenR * temperature);	// kg

    if(car->carElt->_options.option_springs == 0)
        SuspSect[index] = SuspSect1[index];
    else if(car->carElt->_options.option_springs == 1)
        SuspSect[index] = SuspSect2[index];
    else
        SuspSect[index] = SuspSect3[index];

    /* components */
    SimSuspConfig(car, hdle, SuspSect[index], &(wheel->susp), index);
    SimBrakeConfig(hdle, BrkSect[index], &(wheel->brake));

    carElt->_rimRadius(index) = rimdiam / 2.0f;

    if (tireheight > 0.0)
        carElt->_tireHeight(index) = tireheight;
    else
        carElt->_tireHeight(index) = tirewidth * tireratio;

    carElt->_tireWidth(index) = tirewidth;
    carElt->_brakeDiskRadius(index) = wheel->brake.radius;
    carElt->_wheelRadius(index) = wheel->radius;

    /* initialize carElt values even if tire temperature and wear feature is not enabled */
    carElt->_tyreT_ideal(index) = wheel->Tideal;
    carElt->_tyreT_in(index) = wheel->Ttire;
    carElt->_tyreT_mid(index) = wheel->Ttire;
    carElt->_tyreT_out(index) = wheel->Ttire;
    carElt->_tyreCondition(index) = 1.0;
    carElt->_tyreTreadDepth(index) = wheel->treadDepth;
    carElt->_tyreCurrentPressure(index) = wheel->pressure;
    carElt->_tyreCompound(index) = wheel->tireSet;

    wheel->mfC = (tdble)(2.0 - asin(RFactor) * 2.0 / PI);
    wheel->mfB = Ca / wheel->mfC;
    wheel->mfE = EFactor;

    wheel->lfK = log((1.0f - wheel->lfMin) / (wheel->lfMax - wheel->lfMin));

    wheel->feedBack.I += wheel->I;
    wheel->feedBack.spinVel = 0.0f;
    wheel->feedBack.Tq = 0.0f;
    wheel->feedBack.brkTq = 0.0f;
    wheel->torques.x = wheel->torques.y = wheel->torques.z = 0.0f;

    /* calculate optimal slip value */
    tdble s, Bx, low, high;
    int i;
    //wheel->mfC * atan(Bx * (1.0f - wheel->mfE) + wheel->mfE * atan(Bx)) == PI/2
    low = 0.0;
    high = wheel->mfB;

    if (wheel->mfC * atan(high * (1.0f - wheel->mfE) + wheel->mfE * atan(high)) < PI_2)
    {
        /* tire parameters are unphysical*/
        s = 1.0;
        GfLogWarning("Tire magic curve parameters are unphysical!");
    }
    else
    {
        for (i = 0; i < 32; i++)
        {
            Bx = (tdble)(0.5 * (low + high));
            if (wheel->mfC * atan(Bx * (1.0f - wheel->mfE) + wheel->mfE * atan(Bx)) < PI_2)
            {
                low = Bx;
            }
            else
            {
                high = Bx;
            }
        }

        s = (tdble)(0.5 * (low + high) / wheel->mfB);
    }

    car->carElt->_wheelSlipOpt(index) = s;
    GfLogDebug("SimuV4 MU = %.3f - Topt = %.2f - Tinit = %.2f - wear = %.2f\n",
              wheel->mu, K2C(wheel->Tideal), K2C(wheel->Tinit), wheel->wearFactor);
}

void SimWheelReConfig(tCar *car, int index)
{/* called by SimCarReConfig in car.cpp */
    tCarElt *carElt = car->carElt;
    tWheel *wheel = &(car->wheel[index]);
    tdble x0;

    tCarSetupItem *setupRideHeight = &(car->carElt->setup.rideHeight[index]);
    tCarSetupItem *setupToe = &(car->carElt->setup.toe[index]);
    tCarSetupItem *setupCamber = &(car->carElt->setup.camber[index]);
    tCarSetupItem *setupPressure = &(car->carElt->setup.tirePressure[index]);
    tCarSetupItem *setupOpLoad = &(car->carElt->setup.tireOpLoad[index]);
    tCarSetupItem *setupCompound = &(car->carElt->setup.tireCompound);
    tdble patchLen;

    GfLogDebug("# Simu Wheel %i Toe = %.3f\n", index, setupToe->desired_value);

    if (setupToe->changed)
    {
        wheel->staticPos.az = MIN(setupToe->max, MAX(setupToe->min, setupToe->desired_value));
        setupToe->value = wheel->staticPos.az;
        setupToe->changed = false;
    }

    GfLogDebug("# Simu Wheel %i Camber = %.3f\n", index, setupCamber->desired_value);

    if (setupCamber->changed)
    {
        wheel->staticPos.ax = MIN(setupCamber->max, MAX(setupCamber->min, setupCamber->desired_value));
        if (index % 2)
        {
            wheel->relPos.ax = -wheel->staticPos.ax;
        }
        else
        {
            wheel->relPos.ax = wheel->staticPos.ax;
        }

        wheel->camber = MIN(setupCamber->max, MAX(setupCamber->min, setupCamber->desired_value));
        wheel->camberNow = wheel->camber;
        wheel->cosax = cos(wheel->relPos.ax);
        wheel->sinax = sin(wheel->relPos.ax);
        setupCamber->value = wheel->staticPos.ax;
        setupCamber -> changed = false;
    }

    GfLogDebug("# Simu Wheel %i Pressure = %.3f\n", index, setupPressure->desired_value);

    if ( setupPressure->changed)
    {
        wheel->pressure = MIN(setupPressure->max, MAX(setupPressure->min, setupPressure->desired_value));
        patchLen = wheel->weight0 / (carElt->_tireWidth(index) * wheel->pressure);
        wheel->tireSpringRate = wheel->weight0 / (wheel->radius * (1.0f - cos(asin(patchLen / (2.0f * wheel->radius)))));
        setupPressure->value = wheel->pressure;
        setupPressure->changed = false;
        GfLogDebug(" # Car simu setup Pressure simuReWheelReConfig = %.2f\n", wheel->pressure);
    }

    if (setupOpLoad->changed)
    {
        wheel->opLoad = MIN(setupOpLoad->max, MAX(setupOpLoad->min, setupOpLoad->desired_value));
        setupOpLoad->value = wheel->opLoad;
        setupOpLoad->changed = false;
    }

    if (car->features & FEAT_COMPOUNDS && car->options->compounds)
    {
        wheel->tireSet = MIN(setupCompound->max, MAX(setupCompound->min, setupCompound->desired_value));
        GfLogDebug("# Tireset value = %d\n", wheel->tireSet);
        setupCompound->value = wheel->tireSet;
        setupCompound->changed = false;
        wheel->mu = wheel->muC[wheel->tireSet];
        wheel->Tinit = wheel->TinitC[wheel->tireSet];
        wheel->Tideal = wheel->TidealC[wheel->tireSet];
        wheel->hysteresisFactor = wheel->hysteresisFactorC[wheel->tireSet];
        wheel->wearFactor = wheel->wearFactorC[wheel->tireSet];
        GfLogDebug("# SimuV4 tire compound changed mu = %.3f - hysteresis = %.2f - wear factor = %.7f\n", wheel->mu, wheel->hysteresisFactor,
                  wheel->wearFactor);
    }

    x0 = setupRideHeight->value;
    SimSuspReConfig(car, &(wheel->susp), index, wheel->weight0, x0);
    GfLogDebug("SimuV4 MU = %.3f - Topt = %.2f - Tinit = %.2f - wear = %.2f\n",
              wheel->mu, K2C(wheel->Tideal), K2C(wheel->Tinit), wheel->wearFactor);
}

void SimWheelUpdateRide(tCar *car, int index)
{
    tWheel *wheel = &(car->wheel[index]);
    tdble Zroad;

    // compute suspension travel
    RtTrackGlobal2Local(car->trkPos.seg, wheel->pos.x, wheel->pos.y, &(wheel->trkPos), TR_LPOS_SEGMENT);
    wheel->zRoad = Zroad = RtTrackHeightL(&(wheel->trkPos));
    // on a curb inside a plan border (experimental), the border as the curb is, so
    // the grip, the rolling resistance, the sound and the skid marks are the curb's
    wheel->trkPos.seg = RtTrackSurfaceSegL(&(wheel->trkPos));

    // Wheel susp.x is not the wheel movement, look at SimSuspCheckIn, it becomes there scaled with
    // susp->spring.bellcrank, so we invert this here.

    tdble new_susp_x = (wheel->susp.x - wheel->susp.v * SimDeltaTime) / wheel->susp.spring.bellcrank;
    tdble max_extend =  wheel->pos.z - Zroad;
    wheel->rideHeight = max_extend;

    if (max_extend > new_susp_x + 0.01)
    {
        wheel->susp.state = SIM_WH_INAIR;
    }
    else
    {
        wheel->susp.state = 0;
    }

    if (max_extend < new_susp_x)
    {
        new_susp_x = max_extend;
    }

    tdble prex = wheel->susp.x;
    tdble prev = wheel->susp.v;
    wheel->susp.x = new_susp_x;

    if (car->options->alignment_damage && wheel->rotational_damage_x > 0.0)
    {
        wheel->relPos.ax += wheel->rotational_damage_x * sin(wheel->relPos.ay + wheel->bent_damage_x);
        wheel->relPos.az += wheel->rotational_damage_z * cos(wheel->relPos.ay + wheel->bent_damage_z);
        GfLogDebug("# Damage true !! \n");
    }

    // verify the suspension travel, beware, wheel->susp.x will be scaled by SimSuspCheckIn
    SimSuspCheckIn(&(wheel->susp));
    wheel->susp.v = (prex - wheel->susp.x) / SimDeltaTime;
    wheel->susp.a = (prev - wheel->susp.v) / SimDeltaTime;

    // update wheel brake
    SimBrakeUpdate(car, wheel, &(wheel->brake));

    // Option TCL ...
    if (car->features & FEAT_TCLINSIMU)
    {
        if (index == 3)
        {	// After using the values for the last wheel
            tEngine	*engine = &(car->engine);
            engine->TCL = 1.0;			// Reset the TCL accel command
        }
    }
    // ... Option TCL
}

/* Camber change from the suspension, relative to the road (rad, same sign as
 * the setup camber: negative = top of the tyre leans in towards the car).
 * Independent wheels: camber gain with bump travel, plus the wheel tilting
 * with the body as it rolls. Solid axle (coupling 1): both wheels stay square
 * to the line between their contact patches, so only the road heights under
 * the two wheels matter. In both cases the road's own sideways slope under
 * the wheel is taken off, so a banked corner is not counted as camber. */
static tdble dynamicCamber(tCar *car, int index)
{
    tWheel *wheel = &(car->wheel[index]);
    tAxle *axle = &(car->axle[index / 2]);
    const tdble side = (index % 2) ? 1.0f : -1.0f; /* left wheel: outward is +y */

    t3Dd normal;
    RtTrackSurfaceNormalL(&(wheel->trkPos), &normal);
    const tdble yaw = car->DynGCg.pos.az;
    const tdble roadTilt = -normal.x * sin(yaw) + normal.y * cos(yaw); /* road normal along the car's y axis */
    const tdble bodyTilt = -sin(car->DynGCg.pos.ax);
    const tdble bump = (wheel->susp.spring.x0 - wheel->susp.x) / wheel->susp.spring.bellcrank;

    const tdble independent = axle->camberGain * bump + side * (bodyTilt - roadTilt);
    const tdble c = axle->camberCoupling;
    if (c <= 0.0f)
        return independent;

    const tWheel *right = &(car->wheel[index & ~1]);
    const tWheel *left = &(car->wheel[index | 1]);
    const tdble track = left->staticPos.y - right->staticPos.y;
    const tdble axleTilt = -atan2(left->zRoad - right->zRoad, track);

    return (1.0f - c) * independent + c * side * (axleTilt - roadTilt);
}

void SimWheelUpdateForce(tCar *car, int index)
{
    tWheel *wheel = &(car->wheel[index]);
    tdble axleFz = wheel->axleFz;
    tdble vt, v, v2, wrl; // wheel related velocity
    tdble Fn, Ft;
    tdble waz;
    tdble CosA, SinA;
    tdble s, sa, sx, sy; // slip vector
    tdble stmp, F, Bx;
    tdble mu;
    tdble MaxTorqueSlipAngle;
    tdble tireCond = 1.0;
    tdble reaction_force = 0.0f;
    wheel->state = 0;

    // VERTICAL STUFF CONSIDERING SMALL PITCH AND ROLL ANGLES
    // update suspension force
    SimSuspUpdate(&(wheel->susp));
    // check suspension state
    wheel->state |= wheel->susp.state;

    if ( ((wheel->state & SIM_SUSP_EXT) == 0) && ((wheel->state & SIM_WH_INAIR) == 0) )
    {
        wheel->forces.z = axleFz + wheel->susp.force + wheel->axleFz3rd;

        if (car->features & FEAT_FIXEDWHEELFORCE)
        {
            wheel->susp.v -= wheel->susp.spring.bellcrank * SimDeltaTime * wheel->forces.z / wheel->mass;
        }
        else
        {
            wheel->susp.v -= wheel->susp.spring.bellcrank * SimDeltaTime * wheel->susp.force / wheel->mass;
        }

        if (wheel->forces.z < 0.0f)
        {
            wheel->forces.z = 0.0f;
        }
    }
    else
    {
        if (wheel->state & SIM_SUSP_EXT)
        {
            /* calculate the force needed to reach susp->spring.xMax
             * it becomes 0 from the 2. time step being extended
             * works even if both SIM_SUSP_EXT and SIM_WH_INAIR is set */
            wheel->forces.z = -wheel->susp.a * wheel->mass / wheel->susp.spring.bellcrank;
            wheel->susp.v = 0.0f;
        }
        else
        { //SIM_WH_INAIR is set, but SIM_SUSP_EXT is not
            wheel->forces.z = axleFz + wheel->susp.force + wheel->axleFz3rd;

            if (car->features & FEAT_FIXEDWHEELFORCE)
            {
                wheel->susp.v -= wheel->susp.spring.bellcrank * SimDeltaTime * wheel->forces.z / wheel->mass;
            }
            else
            {
                wheel->susp.v -= wheel->susp.spring.bellcrank * SimDeltaTime * wheel->susp.force / wheel->mass;
            }

            wheel->forces.z = 0.0f; /* zero for zero grip and prevent getting into the air */
        }
    }

    reaction_force = wheel->forces.z;

    // update wheel coord, center relative to GC
    wheel->relPos.z = - wheel->susp.x / wheel->susp.spring.bellcrank + wheel->radius;

    // HORIZONTAL FORCES
    waz = wheel->steer + wheel->staticPos.az;
    CosA = cos(waz);
    SinA = sin(waz);

    // tangent velocity.
    vt = wheel->bodyVel.x * CosA + wheel->bodyVel.y * SinA;
    v2 = wheel->bodyVel.x * wheel->bodyVel.x + wheel->bodyVel.y * wheel->bodyVel.y;
    v = sqrt(v2);

    // slip angle ? from [0 =  means the tire is going straight ahead (no slip)]
    //              to   [3-6 = there is slip]
    if (v < 0.000001f)
    {
        sa = 0.0f;
    }
    else
    {
        sa = atan2(wheel->bodyVel.y, wheel->bodyVel.x) - waz;
    }

    FLOAT_NORM_PI_PI(sa);

    // slip ratio = the spin velocity divided by its actual world velocity. A slip ratio of -1 means full braking lock; a ratio of 0 means the tire is spinning at the exact same rate as the road is disappearing below it. A slip ratio of 1 means it's spinning.
    wrl = wheel->spinVel * wheel->radius;

    if ((wheel->state & SIM_SUSP_EXT) != 0)
    {
        sx = sy = 0.0f;
    }
    else if (v < 0.000001f)
    {
        if (car->features & FEAT_SLOWGRIP)
        {
            sx = -wrl;
        }
        else
        {
            sx = wrl;
        }

        sy = 0.0f;
    }
    else
    {
        /* Sideways slip is the sideways velocity over the speed: near a standstill a few
           cm/s sideways (the body rolling moves the contact patch) would be a large slip and
           nearly all the grip, which rolls the body back the other way, and so on. Below
           LATERAL_SLIP_SPEED it is taken over that speed instead, so the sideways force
           grows with the sideways velocity and damps the motion, as sx does with
           FEAT_SLOWGRIP. */
        const tdble LATERAL_SLIP_SPEED = 1.0f;
        if (car->features & FEAT_SLOWGRIP)
        {
            sx = (vt - wrl) / MAX(fabs(vt), 1.0f); //avoid divergence
        }
        else
        {
            sx = (vt - wrl) / fabs(vt);
        }
        sy = sin(sa) * MIN(1.0f, v / LATERAL_SLIP_SPEED);
    }

    Ft = 0.0f;
    Fn = 0.0f;
    s = sqrt(sx*sx+sy*sy);

    {
        // calculate _skid and _reaction for sound.
        if (v < 2.0f)
        {
            car->carElt->_skid[index] = 0.0f;
        }
        else
        {
            car->carElt->_skid[index] =  MIN(1.0f, (s*reaction_force*0.0002f));
        }

        car->carElt->_reaction[index] = reaction_force;
    }

    tdble casterCamber = sin(wheel->staticPos.ay) * wheel->steer;
    tdble camber = wheel->staticPos.ax + ((index % 2) ? casterCamber : -casterCamber);

    if (car->features & FEAT_DYNCAMBER)
    {
        camber += dynamicCamber(car, index);
    }

    wheel->camberNow = camber;
    wheel->relPos.ax = (index % 2) ? -camber : camber;

    stmp = MIN(s, 150.0f);

    // MAGIC FORMULA
    Bx = wheel->mfB * stmp;
    F = sin(wheel->mfC * atan(Bx * (1.0f - wheel->mfE) + wheel->mfE * atan(Bx))) * (1.0f + stmp * simSkidFactor[car->carElt->_skillLevel]);

    // load sensitivity
    mu = wheel->mu * (wheel->lfMin + (wheel->lfMax - wheel->lfMin) * exp(wheel->lfK * wheel->forces.z / wheel->opLoad));

    //temperature and degradation
    if (car->options->tyre_temperature)
    {
        if (wheel->rotational_damage_x > 0.0f)
            wheel->staticPos.az = wheel->rotational_damage_x;
            //tireCond = 0.25f;
        //else
        tireCond = wheel->currentGripFactor;

        mu *= tireCond;
    }

    F *= wheel->forces.z * mu * wheel->trkPos.seg->surface->kFriction * (1.0f + 0.05f * sin(-camber * 18.0f));	/* coeff */

    /* aligning torque for force feedback */
    if ( (s > 0.000001f) && (v>1.5f) )
    {
        //maximal torque at wheel slip angle = TorqueRatio * wheel slip angle at maximal side force
        MaxTorqueSlipAngle = wheel->AlignTqFactor * asin(car->carElt->_wheelSlipOpt(index));
        wheel->torqueAlign = 0.025 * wheel->forces.z * mu * wheel->trkPos.seg->surface->kFriction * sin(2.0f * atan(sa / MaxTorqueSlipAngle));
    }
    else
        wheel->torqueAlign = 0.0f;

    // For debugging weather simultation on some tracks
#ifdef SD_DEBUG
    //GfLogDebug("Simu v2.1 kFriction : %f   ", wheel->trkPos.seg->surface->kFriction);
#endif

    /*if (wheel->rotational_damage_x > 0.0f)
        wheel->rollRes = wheel->forces.z * 0.43;
    else*/
        wheel->rollRes = wheel->forces.z * wheel->trkPos.seg->surface->kRollRes;

    car->carElt->priv.wheel[index].rollRes = wheel->rollRes;

    if (s > 0.000001f)
    {
        // wheel axis based
        Ft -= F * sx / s;
        Fn -= F * sy / s;
    }
    else
    {
        Ft -=F;
    }

    if ( !(car->features & FEAT_SLOWGRIP) )
    {
        FLOAT_RELAXATION2(Fn, wheel->preFn, 50.0f);
        FLOAT_RELAXATION2(Ft, wheel->preFt, 50.0f);
    }

    wheel->relPos.az = waz;

    wheel->forces.x = Ft * CosA - Fn * SinA;
    wheel->forces.y = Ft * SinA + Fn * CosA;

    /* caster's part of the aligning torque: the tire's lateral force acts behind the
       steering axis by the mechanical trail, turning the wheel back as the pneumatic
       trail does (Fn is against the slip angle, the aligning torque with it) */
    if (v > 1.5f)
        wheel->torqueAlign -= Fn * wheel->casterTrail;

    wheel->spinTq = Ft * wheel->radius;
    wheel->sa = sa;
    wheel->sx = sx;
    wheel->tireSlip = stmp;

    wheel->feedBack.spinVel = wheel->spinVel;
    wheel->feedBack.Tq = wheel->spinTq;
    wheel->feedBack.brkTq = wheel->brake.Tq;

    car->carElt->_wheelFx(index) = wheel->forces.x;
    car->carElt->_wheelFy(index) = wheel->forces.y;
    car->carElt->_wheelFz(index) = wheel->forces.z;
    car->carElt->_wheelSlipNorm(index) = stmp;
    car->carElt->_wheelSlipSide(index) = sy*v;
    car->carElt->_wheelSlipAccel(index) = sx*v;
    car->carElt->_reaction[index] = reaction_force;
    car->carElt->_tyreEffMu(index) = mu;

    //tdble Work = 0.0;

    /* update tire temperature and degradation */
    if (car->options->tyre_temperature)
    {
        SimWheelUpdateTire(car, index);
    }

    // Option TCL ...
    if (car->features & FEAT_TCLINSIMU)
    {
        //tdble TCL_SlipScale = 1.00f;	// Make it be a parameter later
        //tdble TCL_AccelScale = 0.9f;	// Make it be a parameter later

        tEngine	*engine = &(car->engine); // Get engine

        if (sx < -car->TCL_SlipScale)          // Slip is over our limit
        {	// Store the TCL_Brake command for this wheel
            wheel->brake.TCL = -sx;
            // Store the minimum TCL_Accel command for the engine
            engine->TCL = (tdble) MIN(car->TCL_AccelScale * wheel->brake.TCL,engine->TCL);
            // fprintf(stderr,"sx: %.1f TCL: %.3f %%\n",sx,wheel->brake.TCL);
        };
    }
    // ... Option TCL

    // Option ABS ...
    if (car->features & FEAT_ABSINSIMU)
    {
        //tdble ABS_SlipScale = 0.1f;		// Make it be a parameter later
        //tdble ABS_BrakeScale = 1.0f;	// Make it be a parameter later

        // If slip is over the limit, reduce brake command for this wheel
        if (sx > car->ABS_SlipScale)
            wheel->brake.ABS = (tdble) MAX(0.0,MIN(1.0,1 - car->ABS_BrakeScale * sx));
        else
            wheel->brake.ABS = 1.0f;
    }
    // ... Option ABS
}

void SimWheelUpdateRotation(tCar *car)
{
    int i;
    tWheel *wheel;
    tdble deltan;
    tdble cosaz, sinaz;

    tdble maxslip = 0.0;

    for (i = 0; i < 4; i++)
    {
        wheel = &(car->wheel[i]);

        if (wheel->rotational_damage_x > 0.0f)
            wheel->relPos.ay += sin(wheel->rotational_damage_z) * SimDeltaTime;

        /*calculate gyroscopic forces*/
        cosaz = cos(wheel->relPos.az);
        sinaz = sin(wheel->relPos.az);

        if( (i == 0) || (i == 1) )
        {
            wheel->torques.y = wheel->torques.x * sinaz;
            wheel->torques.x = wheel->torques.x * cosaz;
        }
        else
        {
            wheel->torques.x = wheel->torques.y =0.0;
        }

        deltan = -(wheel->in.spinVel - wheel->prespinVel) * wheel->I / SimDeltaTime;
        wheel->torques.x -= deltan * wheel->cosax *sinaz;
        wheel->torques.y += deltan * wheel->cosax *cosaz;
        wheel->torques.z = deltan * wheel->sinax;
        /*update rotation*/
        wheel->spinVel = wheel->in.spinVel;

        if ( (car->features & FEAT_SLOWGRIP) && (wheel->brake.Tq <= 1.0) && (car->ctrl->accelCmd * car->transmission.clutch.transferValue < 0.05) )
        {
            /* prevent wheelspin value oscillating around wheel tangential velocity */
            tdble waz = wheel->steer + wheel->staticPos.az;
            tdble vt = wheel->bodyVel.x * cos(waz) + wheel->bodyVel.y * sin(waz);
            tdble wrl = wheel->spinVel * wheel->radius;
            tdble oldwrl = wheel->prespinVel * wheel->radius;

            if( (vt-wrl)*(vt-oldwrl) < 0.0 )
            {
                wheel->spinVel = vt / wheel->radius;
            }

            wheel->prespinVel = wheel->spinVel;
        }
        else
        {
            FLOAT_RELAXATION2(wheel->spinVel, wheel->prespinVel, 50.0f);
        }

        wheel->relPos.ay += wheel->spinVel * SimDeltaTime;
        FLOAT_NORM_PI_PI(wheel->relPos.ay);
        car->carElt->_wheelSpinVel(i) = wheel->spinVel;

        // Option TCL ...
        if (car->features & FEAT_TCLINSIMU)
        {
            if (maxslip < wheel->brake.TCL)
                maxslip = wheel->brake.TCL;
        }
        // ... Option TCL
    }

    // Option TCL ...
    if (maxslip > 0.0)
    {
        for (i = 0; i < 4; i++)
        {
            wheel = &(car->wheel[i]);
            if (wheel->brake.TCL != maxslip)
                wheel->brake.TCL = 0.0;
        }
    }
    // ... Option TCL
}

void SimUpdateFreeWheels(tCar *car, int axlenb)
{
    int i;
    tWheel *wheel;
    tdble BrTq;		// brake torque
    tdble ndot;		// rotation acceleration
    tdble I;

    for (i = axlenb * 2; i < axlenb * 2 + 2; i++)
    {
        wheel = &(car->wheel[i]);

        I = wheel->I + car->axle[axlenb].I / 2.0f;

        ndot = SimDeltaTime * wheel->spinTq / I;
        wheel->spinVel -= ndot;

        BrTq = (tdble)(- SIGN(wheel->spinVel) * wheel->brake.Tq);
        ndot = SimDeltaTime * BrTq / I;

        if (fabs(ndot) > fabs(wheel->spinVel))
        {
            ndot = -wheel->spinVel;
        }

        wheel->spinVel += ndot;
        wheel->in.spinVel = wheel->spinVel;
    }
}

void SimWheelUpdateTire(tCar *car, int index)
{
    if (car->carElt->info.skillLevel <= 3 || car->carElt->race.distRaced < 1.0)
    {
        return;
    }

    tWheel *wheel = &(car->wheel[index]);
    const tdble camber = (car->features & FEAT_DYNCAMBER) ? wheel->camberNow : wheel->camber;

#if 0
    tdble normalForce = wheel->forces.z;
#else
    tdble normalForce = wheel->forces.z;
    tdble adjustTemp;

    if (camber == 0.0)
        adjustTemp = 1.0 / (((wheel->pressure / 6894.60 * 5.6)) * 0.1);
    else
        adjustTemp = 1.0 / (((wheel->pressure / 6894.60) * fabs(camber * 1150.0)) * 0.1);
    GfLogDebug("# Adjust Temp = %.8f Wheel Index = %i\n", adjustTemp, index);

    if (normalForce > wheel->opLoad)
    {
        if (camber == 0.0)
            normalForce -= (wheel->pressure / 5894.6);
        else
            normalForce -= (wheel->pressure / 5894.6) * fabs(camber * 1150.0);
    }
    else
    {
        if (camber == 0.0)
            normalForce += (wheel->pressure / 3894.6);
        else
            normalForce += (wheel->pressure / 3894.6) * fabs(camber * 1150.0);
    }

    GfLogDebug("# Wheel Index = %i - Wheel pressure = %.8f - Wheel Camber = %.3f - adjust = %.2f\n",
        index, wheel->pressure, camber, (wheel->pressure / 6894.6) * fabs(camber * 1150.0));
#endif
    tdble slip = wheel->tireSlip;

    tdble wheelSpeed = fabs(wheel->spinVel * wheel->radius);
    tdble deltaTemperature = wheel->Ttire - Tair;

    // Calculate factor for energy which is turned into heat, according papers this seems to be pretty constant
    // for a specific construction and constant slip (empiric value with model validation, called hysteresis).
    // A value of 0.1 is available in papers, so for 10% slip I head for 0.1, where 0.05 come from rolling and
    // the other 0.05 from slip. Additionaly the hysteresis goes down with wear.
    tdble elasticity = (wheel->pressure - SimAirPressure)/(wheel->currentPressure - SimAirPressure);
    tdble hysteresis = (0.05f * (sqrt(1.0f - wheel->currentWear)) * elasticity + 0.5f * slip) * wheel->hysteresisFactor;

    // Calculate energy input for the tire
    tdble energyGain = normalForce * wheelSpeed * SimDeltaTime * (hysteresis + adjustTemp);

    // Calculate energy loss of the tire (convection, convection model approximation from papers,
    // 5.9f + airspeed*3.7f [W/(meter*meter*Kelvin)]). Because the model is linear it is reasonable to apply
    // it to the whole tire at once (no subdivision in elements).
    tdble energyLoss = (5.9f + wheelSpeed * 3.7f) * deltaTemperature * wheel->tireConvectionSurface * SimDeltaTime;

    tdble deltaEnergy = energyGain - energyLoss;

    // Calculate heat capacity. Basically the heat capacity of the gas in the tire accounts for a "normal" TORCS tire
    // around 2 percent of the whole tire heat capacity, so one could neglect this. I put it into the model because it:
    // - is more than 1 percent
    // - you could think of some tire build where this ratio is significantly higher (e.g. 4 percent)
    //
    // Because the tire is a sufficiently rigid volume we assume for the isochoric process (constant volume, variable
    // pressure and temperature).
    //
    // Material properties: The heat capacity of nitorgen N2 is "almost" constant over our temperature ranges:
    // 29.1 (at 25°C) vs 29.3 (at 100°C) [J/(mol*Kelvin)]. So this is assumed constant, error less than 1 percent.
    // But this does not apply for Rubber (NR):
    // 1.982 (at 20°C) [J/(g*Kelvin)] vs 2.121 (at 100°C), so this is more than 6 percent.
    tdble tireCelsius = wheel->Ttire - 273.15f;
    tdble cpRubber = 2009.0f - 1.962f * tireCelsius + 3.077f * tireCelsius * tireCelsius / 100.0f;

    // Calculate the actual rubber mass. This is some base mass (constant) plus the mass of the tread (dynamic,
    // wears down).
    tdble actualRubberMass = wheel->treadMass*(1.0f - wheel->currentWear) + wheel->baseMass;

    // Calculate actual heat capacity
    const tdble cvNitrogen = 1041.0f - 296.8f;	// cv = cp - R, [J/(kg*Kelvin)]
    tdble heatCapacity = cpRubber * actualRubberMass + cvNitrogen * wheel->tireGasMass;
    bool puncture = false;

    // Energy transfer into the tire
    wheel->Ttire += deltaEnergy / heatCapacity;

    if (wheel->Ttire > 473.15f)
        wheel->Ttire = 473.15f;

    wheel->currentPressure = wheel->Ttire / wheel->Tinit * wheel->pressure;

    // Wear
    double deltaWear = (wheel->currentPressure - SimAirPressure) * slip * wheelSpeed * SimDeltaTime * normalForce
            * wheel->wearFactor * 0.00000000000009;

    wheel->currentWear += deltaWear;
    if (wheel->currentWear > 1.0f )
        wheel->currentWear = 1.0f;

    // Graining
    tdble grainTemperature = (wheel->Tideal - wheel->Tinit) * 3.0f / 4.0f + wheel->Tinit;
    tdble deltaGraining = (grainTemperature - wheel->Ttire) * deltaWear;

    if (deltaGraining > 0.0f)
    {
        deltaGraining *= wheel->currentWear;
    }

    wheel->currentGraining += deltaGraining;
    if (wheel->currentGraining > 1.0f)
    {
        wheel->currentGraining = 1.0f;
    }
    else if(wheel->currentGraining < 0.0f)
    {
        wheel->currentGraining = 0.0f;
    }

    // Try to simulate wheel broken
    if (wheel->currentWear > 0.98f && (car->options->tyre_puncture))
    {
        if (puncture == false)
        {
            wheel->relPos.z += (wheel->radius)*(-0.25);
        }

        // Pos arnachique
        double wheelPos = MAX(-0.10, MIN(0.10, sin(wheelSpeed/ (PI * 2))));

        if (wheelPos < -0.10)
            wheelPos  = -0.10;

        wheel->staticPos.az = wheelPos;
        wheel->currentPressure = 0.0f;
        wheel->currentGripFactor = 0.15f;
        puncture = true;
    }
    else
        puncture = false;

    tdble di = (wheel->Ttire - wheel->Tideal)/(wheel->Tideal - wheel->Tinit);
    wheel->currentGripFactor =  ((1.0f-(MIN((di*di), 1.0f)))/4.0f + 3.0f/4.0f) * (1.0f - wheel->currentGraining / 10.0f);

    /*if(wheel->Ttire >= 473.15)
    {
        wheel->currentGripFactor = 0.0;
        wheel->currentPressure = 0.0;
    }*/

    car->carElt->_tyreCondition(index) = wheel->currentGripFactor;
    car->carElt->_tyreT_in(index) = wheel->Ttire;
    car->carElt->_tyreT_mid(index) = wheel->Ttire;
    car->carElt->_tyreT_out(index) = wheel->Ttire;
    car->carElt->_tyreTreadDepth(index) =  1.0 - wheel->currentWear;
    car->carElt->_tyreCurrentPressure(index) = wheel->currentPressure;
    car->carElt->_tyreCompound(index) = wheel->tireSet;
    GfLogDebug("SimuV5 wheel tyre updated Grip = %.2f - Temperature = %.3f - Graining = %.5f - Wear = %.5f - Optimal = %3.2f\n",
                  wheel->currentGripFactor, wheel->Ttire, wheel->currentGraining, wheel->currentWear, car->carElt->_tyreT_ideal(index));
}
