#pragma once
// Incquencer -> Incquencer Out expander bus. Incquencer Out sits to the RIGHT
// of an Incquencer and gives every channel its own jacks, in place of splitting
// the polyphonic outputs. Incquencer writes this into its
// rightExpander.producerMessage each sample and flips; Incquencer Out reads it
// from leftExpander.module->rightExpander.consumerMessage.
static const int IQO_NCH = 8;
enum IqOutCol { IQO_VOCT, IQO_GATE, IQO_VEL, IQO_POS, IQO_MOVE, IQO_NCOL };
struct IncquencerMessage {
	float v[IQO_NCOL][IQO_NCH] = {};
};
