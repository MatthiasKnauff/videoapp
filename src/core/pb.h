// Minimaler Protobuf-Leser (Wire-Format) ohne Schema – reicht für die
// Metadaten von DJI (djmd) und Insta360 (ExtraMetadata).
#pragma once
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace va::pb {

enum class Wire { Varint, Fixed64, Fixed32, Bytes };

struct Field {
    uint32_t num = 0;
    Wire wire = Wire::Varint;
    uint64_t u = 0;          // Varint / Fixed64 / Fixed32 (Bits)
    const uint8_t* data = nullptr; // Bytes
    size_t len = 0;
};

class Msg {
public:
    Msg() = default;
    Msg(const uint8_t* b, size_t n) { parse(b, n); }
    explicit Msg(const std::vector<uint8_t>& v) { parse(v.data(), v.size()); }

    void parse(const uint8_t* b, size_t n);

    const std::vector<Field>& fields() const { return fields_; }
    const Field* get(uint32_t num) const;
    std::vector<const Field*> all(uint32_t num) const;

    std::optional<Msg> sub(uint32_t num) const;
    std::vector<Msg> subs(uint32_t num) const;
    std::optional<std::string> str(uint32_t num) const;
    std::optional<uint64_t> u64(uint32_t num) const;
    std::optional<int64_t> i64(uint32_t num) const;
    std::optional<bool> boolean(uint32_t num) const;
    /// float (fixed32) oder double (fixed64)
    std::optional<double> f64(uint32_t num) const;
    double f64Or(uint32_t num, double d) const { auto v = f64(num); return v ? *v : d; }
    /// repeated float – gepackt oder einzeln
    std::vector<double> floats(uint32_t num) const;
    std::vector<double> doubles(uint32_t num) const;
    std::vector<uint64_t> varints(uint32_t num) const;

private:
    std::vector<Field> fields_;
};

} // namespace va::pb
