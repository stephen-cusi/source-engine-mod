#ifndef C_ENV_TONEMAP_CONTROLLER_H
#define C_ENV_TONEMAP_CONTROLLER_H

// A queued post-processing pass must not hold pointers to the player or controller.
struct OPGMTonemapSettings
{
	bool useCustomAutoExposureMin;
	bool useCustomAutoExposureMax;
	bool useCustomBloomScale;
	float autoExposureMin;
	float autoExposureMax;
	float bloomScale;
	float bloomScaleMinimum;

	void Apply() const;
};

OPGMTonemapSettings OPGM_GetLocalTonemapSettings();

#endif // C_ENV_TONEMAP_CONTROLLER_H
