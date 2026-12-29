# Loudness Equalizer for Windows

A system-wide compressor modelled on the behaviour of the Windows "Loudness Equalization" enhancement, with adjustable
threshold, ratio, knee, attack, release and makeup. Windows 10 (1803 or later) and Windows 11, 64-bit Intel/AMD.

## Use
1. Run `LoudnessEqualizer.exe`. Windows may warn about an unknown publisher, because the app is not code-signed.
2. Pick a playback device, click **Install on device** and approve the administrator prompt. Sound pauses for a few seconds.
3. Play something. The status line turns green when the audio is being processed.

If the status stays on "Installed. Play something", restart the PC once. If that does not help, change **Position** to
**Mix**. Turn off Windows' own Loudness Equalization, or both will be applied.

The window can be closed; processing continues. Double-click a slider to reset it. Mouse wheel and arrow keys fine-tune.
To remove everything, use Settings > Apps > Loudness Equalizer. Device settings are put back as they were.

## Why it adds no delay
The processing runs as an Audio Processing Object inside the Windows audio engine, on the buffer Windows is already
passing along. There is no virtual cable, no extra buffer and no lookahead: output sample N is computed from input
samples up to N. The delay Windows and the hardware already have is unchanged.
The cost of having no lookahead is that a sudden loud sound can pass before the attack reacts. An instant peak limiter
at -0.5 dBFS keeps that from clipping.

## What to know
- Windows only loads Microsoft-signed audio components by default. Installing sets `DisableProtectedAudioDG`, the same
  switch Equalizer APO uses. Some copy-protected media may refuse to play while it is set. Uninstalling removes it.
- Apps that use WASAPI exclusive mode or ASIO bypass all Windows effects, including this one.
- The "Windows-like" preset is an approximation. Attack, release and ratio follow the shortest release setting in a
  third-party reverse-engineered description of the Windows effect (github.com/xoxorwr/pw-loudness-eq). Threshold,
  knee and makeup are estimates. "Footsteps" uses the same attack, release and ratio.

## Build
`./build.sh` with mingw-w64 (Linux or MSYS2). Tests: `tests/dsp_test.cpp` (native), `tests/apo_test.cpp` and
`tests/install_test.cpp` (Wine only; the last one writes to the registry).

| File | Purpose |
|---|---|
| `src/dsp.h` | The compressor |
| `src/apo.cpp` | Audio component loaded by Windows |
| `src/install.cpp` | Installing, attaching to devices, restoring |
| `src/main.cpp` | Control window |
