# Video-App – Klick-Schnitt für 360°- und flache Videos

Version 0.3.0 · Windows 64 Bit · Electron + FFmpeg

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

## Neu in 0.3.0 – Präzisions-Stitching

- **Herstellerkalibrierung aus der Datei:** DJI (.osv) liefert je Objektiv Brennweite, Mittelpunkt und Verzeichnung (Kannala-Brandt), Insta360 (.insv) Mittelpunkt und Bildkreis. Die Verzeichnung wird jenseits von 80° gleichmäßig fortgesetzt (DJIs Kurve kippt sonst an der Naht um).
- **Automatischer Abgleich je Aufnahme:** Lage des zweiten Objektivs, Brennweite und Helligkeit werden so eingestellt, dass die Kanten im Überlappungsbereich übereinstimmen (robust: verdeckte Stellen wie Drohnenrumpf, Gehäuse, Himmel zählen nicht). Der ⚙-Dialog zeigt die Übereinstimmung in Prozent.
- **Objektivzuordnung gemessen** statt geschätzt (Avata 360, Insta360 X4); bei unbekannten Kameras sucht die App sie beim ersten Import selbst.
- **Zweistufig ohne Treppenstufen:** erst Entzerrung 1:1 (remap), dann v360 mit Lanczos-Interpolation – Vorschau, Standbild und Export rechnen identisch. Die Vorschau entsteht jetzt immer aus dem Original (gleiche Farben wie der Export).
- ⚙-Dialog: Kamera flach/aufrecht, Horizont (Neigung/Kippen), „Naht neu abgleichen“, „Objektivzuordnung neu suchen“.

## Neu in 0.2.0

- **360°-Rohdateien direkt:** DJI `.osv` (Avata 360, Osmo 360) und Insta360 `.insv` (X4/X5 mit zwei Spuren, ältere Modelle mit `_00_`/`_10_`-Dateipaar) werden selbst zusammengesetzt (Stitching mit weicher Überblendung an der Naht). Als Vorschau dient die `.LRF`/`.lrv`-Datei, wenn sie daneben liegt.
- **Stitching einstellen** (⚙ an der Datei): Objektivachse, Sichtfeld, Überblendung, Drehung/Spiegeln je Objektiv, Feinkorrektur, „Vorne“. Mit Live-Standbild. Einstellungen lassen sich als Standard je Kamera speichern.
- **Farbe/HDR:** Farbprofil je Datei (automatisch, SDR, HLG, HDR10, D-Log M, Log mit eigener LUT). Bei DJI wird das Profil aus der `.SRT`-Datei erkannt. Export als HDR (HLG, wie iPhone), HDR10 oder SDR – alle Clips werden auf das gemeinsame Ziel umgerechnet (D-Log M mit der DJI-Kurve aus OpenOSV).
- **iPhone-Videos** (HEVC/HLG, Hochformat, Dolby Vision 8.4) werden verarbeitet.
- **Horizont** (Rollen) je Clip.
- **Zeitleiste:** „Datei“, „Alle“ (alle Aufnahmen hintereinander) oder „Schnitt“ (nur die Clips).
- FFmpeg 8.1 (stabile Version) statt Entwicklerversion; Statuszeile zeigt bei Problemen die genaue Fehlermeldung.

## Noch nicht enthalten

- Stabilisierung über die Kreiseldaten (FlowState-Ersatz); Horizontausgleich aus den DJI-Lagedaten.
- Dolby-Vision-Export (geplant über dovi_tool).
- Kameraschwenks innerhalb eines Clips (Keyframes), Reihenfolge der Clips per Ziehen ändern.

## Technik

- `src/main` – Hauptprozess: FFmpeg/FFprobe, Arbeitskopien, Export (`ffmpeg.js`).
- `src/renderer` – Oberfläche, 360°-Vorschau per WebGL (`viewer360.js`).
- `src/shared/clips.js` – Clip-Logik (Klick, Zusammenfügen, Ränder), getestet mit `npm test`.
- Export: FFmpeg-Filter `v360` (gleiche Winkel wie die Vorschau), `concat`, Encoder `hevc_nvenc`/`h264_nvenc` bzw. `libx265`/`libx264`.

Entwickeln: `npm install`, dann `npm start` (FFmpeg im PATH oder unter `vendor/ffmpeg`).
Windows-Paket bauen: `node tools/pack-win.js <Ordner mit ffmpeg.exe/ffprobe.exe/DLLs>`.

FFmpeg-Build: BtbN FFmpeg-Builds n8.1 (win64, GPL, shared). D-Log-M-Kurven und Farbmatrizen: OpenOSV (Apache-2.0, © 2026 The OpenOSV Contributors), Lizenz unter `resources\ffmpeg\FFmpeg-LIZENZ.txt`.
