# LufsMaxx test renders in Ableton

Time needed: about 10 minutes. One export click at the end.

## 1. Set up the first track

1. New Live Set. Set the sample rate to **48000**.
2. Drag `LufsMaxx-test-48k.wav` onto an audio track in Arrangement view, starting at bar 1.
3. Click the clip. In Clip View turn **Warp off**. Leave clip gain at 0 dB.
4. Leave the track volume at 0 dB and pan centred. Keep the Master track empty.
5. Add your Maximizer to the track and set it like this:

| Control | Value |
|---|---|
| Mode | IRC 5 |
| Gain | 0.0 dB |
| Output Level | -0.10 |
| True Peak | off |
| Character | 1.00 |
| Upward Compress | off |
| Soft Clip | off |
| Transient Emphasis | off |
| Stereo Independence | Transient 0 %, Sustain 0 % |

6. Click **True Peak** on, then off. Click **Transient Emphasis** on, then off. (This clears any start-up state.)
7. Rename the track `1 base`.

## 2. Make the other tracks

Duplicate `1 base` seven times (Cmd+D). On each copy change **only** what is listed, then rename it.

| Track name | Change from base |
|---|---|
| `0 dry` | Delete the Maximizer from this track |
| `2 char5` | Character 5.00 |
| `3 char10` | Character 10.00 |
| `4 truepeak` | True Peak on |
| `5 softclip` | Soft Clip on, 100 %, L |
| `6 transient` | Transient Emphasis on, 100 % |
| `7 stereo` | Stereo Independence: Transient 100 %, Sustain 100 % |

Optional, only if you use these features:

| Track name | Change from base |
|---|---|
| `8 upward` | Upward Compress on, +10.0 dB |
| `9 softclipM` | Soft Clip on, 100 %, M |

## 3. Export

1. Click the clip on any track so its full length is selected (about 47 seconds).
2. File > Export Audio/Video.
3. Set:
   - Rendered Track: **All Individual Tracks**
   - Include Return and Master Effects: **off**
   - Render as Loop: off
   - Sample Rate: **48000**
   - File Type: WAV, Bit Depth: **32**
   - Normalize: off, Dither: none
4. Export.

## 4. Upload

Each file should be about 18 MB. Upload all of them (zip them if that is easier).

If a file is much smaller than 18 MB, the selection did not cover the clip. Select the clip again and re-export.
