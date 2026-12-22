#include "pb.h"

namespace va::pb {

static bool varint(const uint8_t* b, size_t n, size_t& i, uint64_t& v)
{
    v = 0;
    int shift = 0;
    while (i < n) {
        uint8_t c = b[i++];
        if (shift < 64) v |= uint64_t(c & 0x7f) << shift;
        if (!(c & 0x80)) return true;
        shift += 7;
        if (shift > 70) return false;
    }
    return false;
}

void Msg::parse(const uint8_t* b, size_t n)
{
    fields_.clear();
    size_t i = 0;
    while (i < n) {
        uint64_t key;
        if (!varint(b, n, i, key)) break;
        Field f;
        f.num = uint32_t(key >> 3);
        uint64_t wt = key & 7;
        if (f.num == 0) break;
        if (wt == 0) {
            if (!varint(b, n, i, f.u)) break;
            f.wire = Wire::Varint;
        } else if (wt == 1) {
            if (i + 8 > n) break;
            std::memcpy(&f.u, b + i, 8);
            i += 8;
            f.wire = Wire::Fixed64;
        } else if (wt == 5) {
            if (i + 4 > n) break;
            uint32_t x;
            std::memcpy(&x, b + i, 4);
            f.u = x;
            i += 4;
            f.wire = Wire::Fixed32;
        } else if (wt == 2) {
            uint64_t len;
            if (!varint(b, n, i, len)) break;
            if (i + len > n) break;
            f.wire = Wire::Bytes;
            f.data = b + i;
            f.len = size_t(len);
            i += size_t(len);
        } else {
            break;
        }
        fields_.push_back(f);
    }
}

const Field* Msg::get(uint32_t num) const
{
    for (const auto& f : fields_)
        if (f.num == num) return &f;
    return nullptr;
}

std::vector<const Field*> Msg::all(uint32_t num) const
{
    std::vector<const Field*> out;
    for (const auto& f : fields_)
        if (f.num == num) out.push_back(&f);
    return out;
}

std::optional<Msg> Msg::sub(uint32_t num) const
{
    const Field* f = get(num);
    if (!f || f->wire != Wire::Bytes) return std::nullopt;
    return Msg(f->data, f->len);
}

std::vector<Msg> Msg::subs(uint32_t num) const
{
    std::vector<Msg> out;
    for (const Field* f : all(num))
        if (f->wire == Wire::Bytes) out.emplace_back(f->data, f->len);
    return out;
}

std::optional<std::string> Msg::str(uint32_t num) const
{
    const Field* f = get(num);
    if (!f || f->wire != Wire::Bytes) return std::nullopt;
    std::string s(reinterpret_cast<const char*>(f->data), f->len);
    while (!s.empty() && s.back() == '\0') s.pop_back();
    return s;
}

std::optional<uint64_t> Msg::u64(uint32_t num) const
{
    const Field* f = get(num);
    if (!f || f->wire == Wire::Bytes) return std::nullopt;
    return f->u;
}

std::optional<int64_t> Msg::i64(uint32_t num) const
{
    auto v = u64(num);
    if (!v) return std::nullopt;
    return int64_t(*v);
}

std::optional<bool> Msg::boolean(uint32_t num) const
{
    auto v = u64(num);
    if (!v) return std::nullopt;
    return *v != 0;
}

std::optional<double> Msg::f64(uint32_t num) const
{
    const Field* f = get(num);
    if (!f) return std::nullopt;
    if (f->wire == Wire::Fixed32) {
        float x;
        uint32_t u = uint32_t(f->u);
        std::memcpy(&x, &u, 4);
        return double(x);
    }
    if (f->wire == Wire::Fixed64) {
        double x;
        std::memcpy(&x, &f->u, 8);
        return x;
    }
    return std::nullopt;
}

std::vector<double> Msg::floats(uint32_t num) const
{
    std::vector<double> out;
    for (const Field* f : all(num)) {
        if (f->wire == Wire::Bytes) {
            for (size_t i = 0; i + 4 <= f->len; i += 4) {
                float x;
                std::memcpy(&x, f->data + i, 4);
                out.push_back(x);
            }
        } else if (f->wire == Wire::Fixed32) {
            float x;
            uint32_t u = uint32_t(f->u);
            std::memcpy(&x, &u, 4);
            out.push_back(x);
        } else if (f->wire == Wire::Fixed64) {
            double x;
            std::memcpy(&x, &f->u, 8);
            out.push_back(x);
        }
    }
    return out;
}

std::vector<double> Msg::doubles(uint32_t num) const
{
    std::vector<double> out;
    for (const Field* f : all(num)) {
        if (f->wire == Wire::Bytes) {
            for (size_t i = 0; i + 8 <= f->len; i += 8) {
                double x;
                std::memcpy(&x, f->data + i, 8);
                out.push_back(x);
            }
        } else if (f->wire == Wire::Fixed64) {
            double x;
            std::memcpy(&x, &f->u, 8);
            out.push_back(x);
        }
    }
    return out;
}

std::vector<uint64_t> Msg::varints(uint32_t num) const
{
    std::vector<uint64_t> out;
    for (const Field* f : all(num)) {
        if (f->wire == Wire::Bytes) {
            size_t i = 0;
            uint64_t v;
            while (i < f->len && varint(f->data, f->len, i, v)) out.push_back(v);
        } else if (f->wire == Wire::Varint) {
            out.push_back(f->u);
        }
    }
    return out;
}

} // namespace va::pb
