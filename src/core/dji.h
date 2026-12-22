// DJI 360°-Kameras (.osv): Metadatenspur "djmd" ("CAM meta").
//
// Das erste Paket trägt Clip-/Stream-Metadaten mit der Objektiv-Kalibrierung
// (PanoDewarpParams: 24 Slots in 12 Paaren slave/master), jedes Paket die
// Bildmetadaten mit fusionierten Lage-Quaternionen (bis 4 kHz) und Drohnendaten.
// Feldnummern nach DJIs dvtm_*.proto (Gyroflow telemetry-parser, MIT).
#pragma once
#include "geom.h"
#include "lens.h"
#include "rig.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace va::dji {

enum class Family { NativeRefine, RefineFar, RefineFarAt, LensGuards, AboveWater, UnderWater, Native };

struct Dewarp {
    double fx = 0, fy = 0, cx = 0, cy = 0;
    std::array<double, 5> k { 0, 0, 0, 0, 0 };
    std::array<double, 2> p { 0, 0 };
    double w = 0, h = 0;
    double yaw = 0, pitch = 90, roll = 0;
    double lensModel = 0, temperature = 0;
    std::vector<dvec2> occlusion;
    std::optional<dquat> camImuQ;

    Lens lens(double size) const;
    /// Rig → Objektiv: Ry(yaw)·Rz(roll)·Rx(pitch−90°) (an Osmo 360 und Avata 360 verifiziert)
    dmat3 rotation() const;
};

struct Slot {
    Family family = Family::Native;
    double distanceM = 0; // für RefineFarAt
    Dewarp slave, master;
    std::string label() const;
    bool isHousing() const { return family == Family::LensGuards || family == Family::AboveWater || family == Family::UnderWater; }
};

struct Clip {
    std::string product, protoFile, serial, firmware;
    std::optional<uint64_t> sensorReadoutNs, lroNs;
    std::optional<std::pair<uint32_t, uint32_t>> sensorSize;
    std::optional<uint32_t> imuRateHz, eis, colorMode;
    std::optional<double> sensorFps;
    uint32_t extriLensMode = 0;
    std::vector<Slot> calibSlots;

    static std::optional<Clip> parse(const uint8_t* packet, size_t len);
    int masterTrack() const;
    const Slot* activeSlot() const;
    std::string modelName() const;
    /// Kamera-Rig mit exakten Objektivlagen für Spuren der Größe size (Pixel).
    std::optional<Rig> rig(double size, const Slot* slot = nullptr) const;
};

struct Frame {
    std::optional<uint64_t> seq;
    uint64_t tsUs = 0;                         // Bild-Zeitstempel (µs seit Einschalten)
    std::optional<std::pair<uint32_t, uint32_t>> exposure; // Belichtung als Bruch (s)
    std::optional<double> iso;
    std::vector<dquat> quats;                  // fusionierte Lage (Körper → Welt), je IMU-Abtastung
    std::optional<uint64_t> quatTsUs;          // Zeitstempel der ersten Abtastung
    std::vector<std::array<float, 6>> raw;     // Roh-IMU gyro xyz (rad/s), acc xyz (g)
    std::optional<uint64_t> rawTsUs;
    std::optional<dvec3> velocity;             // m/s (NED)
    std::optional<dvec3> attitudeDeg;          // Drohne pitch/roll/yaw (Grad)
    std::optional<double> relAltMm;

    static std::optional<Frame> parse(const uint8_t* packet, size_t len);
};

} // namespace va::dji
