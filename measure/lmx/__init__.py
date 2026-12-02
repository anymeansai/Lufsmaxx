"""LufsMaxx measurement toolkit.

Modules:
  io       load WAV files and the test-signal manifest
  align    find the delay and polarity of a render against the dry file
  dsp      small signal helpers (tone fit, demodulation, true peak, loudness)
  measure  one measurement function per segment kind
  analysis align + check + measure one render (what the tools and a fitter call)
  compare  differences between two analysed renders and one overall score
  report   plain-text summaries
  plots    PNG plots (needs matplotlib)
"""

__version__ = "1.0"
