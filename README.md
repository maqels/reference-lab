# Reference Lab

A reference / A-B plugin for learning to mix and master. Put it last on your Master, drag a reference song onto it, and switch between your mix and the reference at matched loudness.

## Install (Mac)

1. Open the **Releases** section on the right side of this page, click the newest one, and download **ReferenceLab-mac.zip**.
2. Unzip it. In the "Reference Lab" folder, **right-click "Install Reference Lab.command" > Open**, then click Open again. (Right-click is needed the first time because the plugin isn't from the App Store.)
3. Quit and reopen Ableton. In Settings > Plug-Ins, turn on **Use Audio Units v2** (or **Use VST3 Plug-In System Folders**) and click Rescan if needed.
4. Find **Reference Lab** under Plug-Ins > maqel. Drop it on the **Master track, last in the chain**.

If the installer won't open, open Terminal, type `bash ` (with a space), drag the .command file into the window, and press Return.

## Use

- **Drag a reference** (WAV, AIFF, MP3, FLAC) onto the plugin, or click Load reference.
- **A/B button** switches between your mix and the reference. To put it on a key: click the triangle on the device title bar, choose **Configure**, click the A/B button once so it shows as a parameter, then press **Cmd+K**, click that parameter and press a key.
- **Level match** turns the reference down (or up) to your mix's measured loudness, so louder doesn't fool you. Hit **Reset meters** after big changes.
- **Follow Ableton**: the reference plays in time with your arrangement. **Loop reference**: drag on the waveform to loop just its hook or verse.
- **Compare: last 5 sec / whole playback** sets how long the tonal balance is averaged.
- **What to work on** shows the biggest differences and what to try.

Measurements follow ITU BS.1770 (K-weighted, gated LUFS).
