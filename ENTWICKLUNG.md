# Video-App – Entwicklung

C++20 · Qt 6 (Widgets, OpenGL, Multimedia, Network, Concurrent) · FFmpeg-Bibliotheken · GLM · OpenGL 3.3 Core

## Bauen

Linux (Entwicklung/Tests):

    sudo apt install qt6-base-dev qt6-multimedia-dev libglm-dev libavcodec-dev libavformat-dev libswscale-dev libswresample-dev libavfilter-dev ninja-build
    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DVA_SAMPLES=/pfad/zu/beispieldateien
    cmake --build build
    build/tests/test_core && build/tests/test_media && xvfb-run -a build/tests/test_render

Windows: siehe `.github/workflows/build-windows.yml` (Qt 6.8 MSVC, FFmpeg aus BtbN `win64-gpl-shared`, `-DFFMPEG_DIR=…`,
`windeployqt`, FFmpeg-DLLs + `ffmpeg.exe` + `dovi_tool.exe` in den Ordner). Das Ergebnis-ZIP hängt an jedem Lauf.

## Module

| Ordner | Inhalt |
|---|---|
| `src/core` | reine Logik ohne GL: Protobuf-Leser (`pb`), Geometrie (`geom`), Linsenmodelle (`lens`), Rig (`rig`), DJI-/Insta360-Metadaten (`dji`, `insta`), Lagefusion (`imu`), Stabilisierung (`stabilize`), Farbe (`color`), Projektmodell (`project`), Beat-Erkennung (`beats`), Motivverfolgung (`track`) |
| `src/media` | FFmpeg: `probe`, `decoder` (Video/Daten/Audio), `encoder` (HEVC/H.264, 10 Bit, HLG/PQ, AAC) |
| `src/render` | `stitcher`: GPU-Stitching der beiden Objektivbilder (Masken, Zwei-Band-Überblendung, Belichtungsangleich, Nahtsuche, Parallaxe-Ausgleich, Projektionen, Farbpipeline, LUT) |
| `src/engine` | `source` (Datei → Rig/Lagedaten/Proxy), `compositor` (Clips, Keyframes, Übergänge, Schärfe, Entrauschen), `exporter` (Film → MP4, Tonmischung, Dolby Vision) |
| `src/app` | Qt-Oberfläche: `mainwindow`, `viewer` (GL-Vorschau), `timeline`, `clippanel`, `exportdialog`, `musicdialog`, `settingsdialog`, `importer`, `audioplayer` |
| `src/cli` | `videoapp-cli`: `info`, `still`, `schnell`, `export` |
| `tests` | Qt-Test: Kern (mit Fixtures aus echten Dateien), Medien, Renderer (braucht Beispieldateien + GL) |

## Konventionen

- Koordinaten wie FFmpeg v360: x rechts, y unten, z vorn (= Achse von Objektiv 0). Rig-System = Bild von Objektiv 0.
  Welt (Stabilisierung): y = unten (Schwerkraft). `AttitudeTrack` speichert R_Welt←Rig(t).
- `MediaItem::trackIndex[i]` ist die Spur von Kalibrier-Objektiv i (Insta360: Objektiv 0 liegt oft auf Spur 1).
- Keyframe-Sichtfeld bezieht sich auf die lange Bildkante; Standard-Ausgabe Hochformat 9:16.
- Fehler an der Ursache beheben, gleiche Bausteine wiederverwenden (z. B. `clickCut`, `editableKeyframe`, `stabFor`).
- Oberflächen-Selbsttest ohne Bedienung: `videoapp <datei> --selbsttest <präfix>` (Bildschirmfotos + Projektdatei).

## Naht-Diagnose

`videoapp-cli still <datei> --zeit 3 --rundum --naht aus|einfach|voll` rendert ohne/mit Nahtverfahren;
`VA_DEBUG_SEAM=1` gibt den gemessenen Belichtungsunterschied an der Naht aus.
