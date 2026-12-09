#pragma once

namespace lufsmaxx {

// Window functions and windowed-sinc FIR design. These run at prepare time, not in process():
// they work in double precision and favour accuracy over speed. None of them allocates.

/** Modified Bessel function of the first kind, order 0. Power series; relative error below
    1e-12 for |x| <= 30. */
double besselI0 (double x);

/** Kaiser window shape parameter for a wanted stopband attenuation in dB (Kaiser's published
    empirical formula). 0 below 21 dB, where a rectangular window is already enough. */
double kaiserBetaForAttenuation (double attenuationDb);

/** Kaiser's published estimate of the number of taps a windowed-sinc filter needs for a
    stopband attenuation in dB and a transition width in radians per sample (2 pi = the
    sample rate). Rounded up; 1 when the request makes no sense (width <= 0). */
int kaiserLengthEstimate (double attenuationDb, double transitionWidthRadians);

/** Symmetric Kaiser window: w[n] == w[length-1-n], and the centre sample of an odd length is
    exactly 1. */
void kaiserWindow (float* w, int length, double beta);

/** Periodic Hann window for STFT analysis: w[n] = 0.5 - 0.5 cos (2 pi n / length).
    Copies shifted by half an (even) length add up to 1. */
void hannWindowPeriodic (float* w, int length);

/** Kaiser-windowed sinc low-pass. cutoffNormalised is the -6 dB point in cycles per sample
    (0 .. 0.5). The taps are symmetric and scaled to add up to `gain`. `taps` is normally odd,
    which puts the delay on a whole sample, (taps - 1) / 2. */
void designLowpassKaiser (float* h, int taps, double cutoffNormalised, double beta, double gain = 1.0);

} // namespace lufsmaxx
