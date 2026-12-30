#include "plugin.hpp"


Plugin* pluginInstance;


void init(Plugin* p) {
	pluginInstance = p;
	p->addModel(modelDrift);
	p->addModel(modelGsx);
	p->addModel(modelFugue);
	p->addModel(modelPhase);
	p->addModel(modelOvertone);
	p->addModel(modelIntone);
	p->addModel(modelTine);
	p->addModel(modelMeter);
	p->addModel(modelMeterExpander);
	p->addModel(modelFugueX);
	p->addModel(modelMetaFugue);
	p->addModel(modelBeat);
	p->addModel(modelNote);
	p->addModel(modelSwell);
	p->addModel(modelShift);
	p->addModel(modelWave);
	p->addModel(modelVac);
	p->addModel(modelMuse);
	p->addModel(modelGravity);
	p->addModel(modelBand);
	p->addModel(modelCycle);
	p->addModel(modelOperator);
	p->addModel(modelOpEnv);
	p->addModel(modelChance);
	p->addModel(modelRecord);
	p->addModel(modelPlay);
	p->addModel(modelRatio);
	p->addModel(modelArrange);
	p->addModel(modelFill);
	p->addModel(modelChime);
	p->addModel(modelCrystal);
	p->addModel(modelLoom);
	p->addModel(modelKey);
	p->addModel(modelSlide);
	p->addModel(modelOpMorph);
	p->addModel(modelHelix);
	p->addModel(modelBrigade);
	p->addModel(modelSpool);
	p->addModel(modelSlideX);
	p->addModel(modelSlice);
	p->addModel(modelKit);
	p->addModel(modelPolyKitIn);
	p->addModel(modelField);
	p->addModel(modelTrace);
	p->addModel(modelSigma);
	p->addModel(modelTouch);
	p->addModel(modelFlock);
	p->addModel(modelFlockIn);
	p->addModel(modelCanon);
	p->addModel(modelCount);
	p->addModel(modelCarillon);
	p->addModel(modelStrata);
	p->addModel(modelCistern);
	p->addModel(modelHocket);
	p->addModel(modelConcrete);
	p->addModel(modelConcreteIn);
	p->addModel(modelCanopy);
	p->addModel(modelWheel);
	p->addModel(modelPole);
	p->addModel(modelStray);
	p->addModel(modelGaramut);
	p->addModel(modelBattery);
	p->addModel(modelWake);
	p->addModel(modelDiapason);
	p->addModel(modelIncquencer);
	p->addModel(modelIncquencerOut);
	p->addModel(modelMirror);
	p->addModel(modelDescant);
	p->addModel(modelShruti);
	p->addModel(modelHarmonium);
	p->addModel(modelSqueezebox);
	p->addModel(modelShiver);
	p->addModel(modelChurn);
	p->addModel(modelStagger);
	p->addModel(modelStem);
	p->addModel(modelDesk);
	p->addModel(modelReturn);
	p->addModel(modelBooth);

	// Add modules here
	// p->addModel(modelMyModule);

	// Any other plugin initialization may go here.
	// As an alternative, consider lazy-loading assets and lookup tables when your module is created to reduce startup times of Rack.
}
