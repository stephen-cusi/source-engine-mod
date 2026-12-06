#ifndef HL2SB_STARTUP_SCREEN_H
#define HL2SB_STARTUP_SCREEN_H

class IMatRenderContext;

struct HL2SBStartupLayout
{
	HL2SBStartupLayout( int width, int height )
	{
		centerX = width / 2;
		markSize = MIN( width * 4 / 5, height * 304 / 1062 );
		markTop = height * 500 / 1062 - markSize / 2;
		barWidth = MIN( width * 4 / 5, height * 480 / 1062 );
		barTop = height * 806 / 1062;
		barHeight = MAX( 3, height * 16 / 1062 );
		barInset = MAX( 1, height * 3 / 1062 );
		statusY = height * 768 / 1062;
		statusFontSize = clamp( height * 11 / 1062, 9, 24 );
	}

	int centerX;
	int barWidth;
	int barHeight;
	int barInset;
	int markSize;
	int markTop;
	int barTop;
	int statusY;
	int statusFontSize;
};

void HL2SB_DrawStartupBackdrop( IMatRenderContext *renderContext, int width, int height, int percent );
void HL2SB_ReleaseStartupBackdrop();
float HL2SB_GetStartupBrightnessScale();

#endif
