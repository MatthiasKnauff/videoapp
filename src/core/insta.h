// Insta360 (.insv): Trailer am Dateiende mit Metadaten (Protobuf),
// Objektiv-Kalibrierung ("offset"-Zeichenketten), Gyro- und Belichtungs-Records.
//
// Aufbau (Gyroflow telemetry-parser, MIT; insta360-rs, Apache-2.0):
//   … [Daten][format u8][id u8][size u32] … [Fußzeile 72 Byte: 32 Füll, size u32,
//   version u32, 32 Byte Kennung "8db42d694ccc418790edff439fe026bf"]
// Neuere Dateien (Version 3) sind "slotted": Record 0 ist eine Tabelle
// (id, format, size, offset) aller Records relativ zum Trailer-Anfang.
#pragma once
#include "geom.h"
#include "lens.h"
#include "rig.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace va::insta {

struct RecordInfo {
    uint8_t id = 0, format = 0;
    uint64_t size = 0;
    uint64_t pos = 0; // absolute Position in der Datei
};

/// Ein Objektiv einer "offset"-Zeichenkette (Grad, Meter, Pixel des
/// Kalibrierrahmens beider Objektive nebeneinander).
struct OffsetLens {
    double radius = 0, xi = 0;
    std::array<double, 2> focal { 0, 0 }, centre { 0, 0 };
    std::array<double, 3> ypr { 0, 0, 0 }, translation { 0, 0, 0 };
    std::vector<double> coeffs;
    double width = 0, height = 0;
    int lensType = 0;
};

struct Offset {
    int version = 0;   // 0 (=v1), 2, 3, 6
    int x = 0;         // Bits 8..15 der Flags; 5 = Bild von Objektiv 0 gespiegelt
    std::vector<OffsetLens> lenses;
    std::string text;
};

std::optional<Offset> parseOffset(const std::string& s);
double classHalfFieldDeg(int lensType);

struct WindowCrop {
    uint32_t srcW = 0, srcH = 0, dstW = 0, dstH = 0;
    int32_t offX = 0, offY = 0;
};

struct Meta {
    std::string serial, camera, firmware;
    std::optional<Offset> offsetV1, offsetV2, offsetV3, offsetV6;
    std::optional<WindowCrop> windowCrop;
    std::optional<std::pair<uint32_t, uint32_t>> dimension;
    std::optional<uint32_t> frameRate, totalTimeS, multiTrackOrder, fileRotate, camPosture, gyroType, panoRecordType;
    std::optional<int64_t> firstFrameTimestampUs;
    std::optional<double> gyroTimestampMs, rollingShutterMs, accRangeG, gyroRangeDps;
    bool isRawGyro = false;

    static Meta parse(const uint8_t* b, size_t n);
    const Offset* bestOffset() const;
};

struct ImuSample {
    uint64_t tUs = 0;
    dvec3 acc;   // g
    dvec3 gyro;  // °/s
};

std::vector<ImuSample> parseGyro(const uint8_t* b, size_t n, const Meta& meta);
std::vector<std::pair<uint64_t, double>> parseExposure(const uint8_t* b, size_t n);

struct File {
    Meta meta;
    std::vector<RecordInfo> records;
    uint32_t trailerVersion = 0;
    std::vector<ImuSample> imu;
    std::vector<std::pair<uint64_t, double>> exposure, exposure2;

    /// Trailer lesen; wirft std::runtime_error bei Fehlern.
    static File read(const std::string& path);
    /// Objektiv 0 der Zeichenkette liegt bei multi_track_order == 1 auf Spur 1 (X4/X5/X6).
    int trackOfLens(int lens) const;
    /// Kamera-Rig für Spuren der Größe size.
    std::optional<Rig> rig(double size) const;
};

} // namespace va::insta
