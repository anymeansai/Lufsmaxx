# LufsMaxx test renders, batch 2

Same test file, same session setup as batch 1. Time needed: about 10 minutes, one export.

## 1. Start from your batch 1 set

1. Open the Live Set you used for batch 1 (or set one up the same way: 48000 Hz, `LufsMaxx-test-48k.wav` at bar 1, Warp off).
2. Keep track `1 base`. You can delete the other batch 1 tracks.

Base settings (same as batch 1): IRC 5, Gain 0.0 dB, Output -0.10, True Peak off, Character 1.00,
Upward Compress off, Soft Clip off, Transient Emphasis off, Stereo Independence 0 % / 0 %.

## 2. Make 15 tracks

Duplicate `1 base` (Cmd+D) for each row. Change **only** what the row says, then rename the track.

| Track name | Change from base |
|---|---|
| `10 char0` | Character 0.00 |
| `11 char2.5` | Character 2.50 |
| `12 char7.5` | Character 7.50 |
| `13 gain6` | Gain 6.0 dB |
| `14 softclipL50` | Soft Clip on, 50 %, L |
| `15 softclipM` | Soft Clip on, 100 %, M |
| `16 softclipH` | Soft Clip on, 100 %, H |
| `17 upward3` | Upward Compress on, +3.0 dB |
| `18 upward6` | Upward Compress on, +6.0 dB |
| `19 transient50` | Transient Emphasis on, 50 % |
| `20 transient200` | Transient Emphasis on, 200 % |
| `21 stereoT100` | Stereo Independence: Transient 100 %, Sustain 0 % (unlink the two sliders first) |
| `22 stereoS100` | Stereo Independence: Transient 0 %, Sustain 100 % |
| `23 stereo50` | Stereo Independence: Transient 50 %, Sustain 50 % |
| `24 tp_char10` | True Peak on, Character 10.00 |

On every new track: after changing the setting, click **True Peak** on and off and **Transient
Emphasis** on and off once (skip the one you just set on), like in batch 1.

## 3. Export

Same as batch 1: select the clip (about 47 s), File > Export Audio/Video, **All Individual
Tracks**, 48000 Hz, WAV, 32-bit, Normalize off, Dither none. Uncheck `1 base` if you like; it is
already here.

## 4. Upload

15 files, about 18 MB each. Send them in groups like last time.
