# Video-App – Klick-Schnitt für 360°- und flache Videos

Version 0.1.0 (Basis) · Windows 64 Bit · Electron + FFmpeg

## Starten

1. `Video-App-Windows.zip` entpacken (z. B. nach `C:\Programme\Video-App` oder auf den Desktop).
2. `Video-App.exe` starten. Eine Installation ist nicht nötig.
   Beim ersten Start kann Windows SmartScreen warnen („Unbekannter Herausgeber“), weil das Programm nicht signiert ist → „Weitere Informationen“ → „Trotzdem ausführen“.

## Bedienung

- **Dateien hineinziehen** (oder auf das Feld klicken). Erkannt werden 360° (Seitenverhältnis 2:1 bzw. 360°-Metadaten) und flache Videos, Quelle Insta360/DJI, HDR (HLG/HDR10) und Dolby Vision.
  Falls die 360°-Erkennung danebenliegt: auf das Schildchen „360°“ bzw. „flach“ an der Datei klicken.
- Beim Import wird im Hintergrund eine kleine **Arbeitskopie** erstellt (Ordner `%APPDATA%\Video-App\proxys`). Exportiert wird immer aus dem Original.
- **Klick-Schnitt:** Clip-Länge wählen (2/3/5/10 s oder eigener Wert), dann in den Filmstreifen klicken. Um jede Klickstelle entsteht ein Clip, mittig.
  - Klick in einen vorhandenen Clip wählt ihn aus.
  - Überlappende Clips werden **zusammengefügt**.
  - Die **Ränder** (weiße Griffe) lassen sich ziehen.
  - Taste **C** setzt einen Clip an der Abspielposition, auch während das Video läuft.
  - Die Leiste über dem Filmstreifen (Zeitskala) setzt nur die Abspielposition, ohne Clip.
  - Zoom-Regler bzw. Strg+Mausrad für lange Aufnahmen.
- **Blickrichtung (360°):** im Vorschaubild ziehen, Mausrad = Sichtfeld, oder die Regler. Sie gilt **pro Clip** für den ausgewählten Clip. Ohne ausgewählten Clip (Esc) ist es die „freie Ansicht“, die neue Clips übernehmen.
- **Alle Clips abspielen** zeigt das Ergebnis vorab am Stück.
- **Export:** alle Clips nacheinander in **ein flaches Video**. Reihenfolge: Dateien wie in der Medienliste, darin nach Zeit.
  - H.265 10 Bit HDR (nur wenn alle Clips dieselbe HDR-Art haben), H.265 SDR oder H.264 SDR.
  - Mit Nvidia-Karte wird über NVENC kodiert, sonst über den Prozessor.
- **Projekt speichern/öffnen** (`.vaprojekt`), Rückgängig/Wiederholen, Tastenkürzel unter „Tasten“.

## Noch nicht enthalten

- Direktes Einlesen der Rohdateien `.insv` (Insta360) und `.osv` (DJI) – bitte vorher in Insta360 Studio bzw. DJI Studio als 360°-MP4 exportieren.
- Dolby-Vision-Export (geplant über dovi_tool).
- Kameraschwenks innerhalb eines Clips (Keyframes), Reihenfolge der Clips per Ziehen ändern.

## Technik

- `src/main` – Hauptprozess: FFmpeg/FFprobe, Arbeitskopien, Export (`ffmpeg.js`).
- `src/renderer` – Oberfläche, 360°-Vorschau per WebGL (`viewer360.js`).
- `src/shared/clips.js` – Clip-Logik (Klick, Zusammenfügen, Ränder), getestet mit `npm test`.
- Export: FFmpeg-Filter `v360` (gleiche Winkel wie die Vorschau), `concat`, Encoder `hevc_nvenc`/`h264_nvenc` bzw. `libx265`/`libx264`.

Entwickeln: `npm install`, dann `npm start` (FFmpeg im PATH oder unter `vendor/ffmpeg`).
Windows-Paket bauen: `node tools/pack-win.js <Ordner mit ffmpeg.exe/ffprobe.exe/DLLs>`.

FFmpeg-Build: BtbN FFmpeg-Builds (win64, GPL, shared), Lizenz unter `resources\ffmpeg\FFmpeg-LIZENZ.txt`.
