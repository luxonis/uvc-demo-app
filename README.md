# Still Capture App

Small native Win32 test app for exploring a webcam's Media Foundation still-image support.

## What it does

- Enumerates video capture devices.
- Inspects streams and native media types exposed by the selected camera.
- Highlights whether a stream is marked as a still-image/photo stream.
- Attempts to capture a single frame to disk, preferring a dedicated still-image stream when one exists.
- Opens a live preview window for a preview/capture UVC stream.

## Current limitation

Some cameras expose an independent photo stream that requires photo-trigger controls beyond a simple read loop. This app still shows those capabilities, but the first implementation may fall back to the regular video stream if a dedicated image stream does not deliver samples on its own.

## Build

From a Developer PowerShell for Visual Studio:

```powershell
cmake -S . -B build
cmake --build build --config Debug
```

If you prefer Visual Studio directly:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022"
cmake --build build --config Debug
```

## Run

```powershell
.\build\Debug\StillCaptureApp.exe
```

Captured files are written to a `captures` folder next to the executable.

## Notes

- The app uses Media Foundation APIs directly.
- It requests `RGB32` from the source reader when possible so captured frames can be written as `.bmp`.
- If the active stream stays encoded as JPEG/MJPG, the app writes the raw buffer as `.jpg`.
