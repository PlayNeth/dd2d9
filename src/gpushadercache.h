// The shaders made for a context, by what each was made from (GpuContext::Impl's psCache and
// litVariants). Private to the Direct3D 9 side.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <unordered_map>

namespace dd2d9 {

// Shader: a Direct3D 9 shader interface, a reference to each held here; null for one that
// couldn't be made (kept so: not tried again). Key: a plain struct, zeroed and then filled: it
// is compared and hashed as bytes, any padding with them, so it is kept as bytes too (a struct's
// copy needn't keep its padding). Looking a shader up allocates nothing, and the one the last
// look-up gave, which most draws ask for again, takes one comparison.
template <class Key, class Shader> class ShaderCache {
    static_assert(std::is_trivially_copyable_v<Key>);

public:
    ShaderCache() = default;
    ShaderCache(const ShaderCache&) = delete;
    ShaderCache& operator=(const ShaderCache&) = delete;

    // The shader kept for `key` (it may be null, one that couldn't be made); null: none yet.
    // Valid until Clear.
    Shader* const* Find(const Key& key) {
        if (last_ && !memcmp(last_->first.bytes, &key, sizeof key)) return &last_->second;
        const auto it = map_.find(Bytes(key));
        if (it == map_.end()) return nullptr;
        last_ = &*it;
        return &it->second;
    }
    // Keeps `shader` (or null) for `key`, which has none yet: the reference is the cache's now.
    // Returns its place, valid until Clear.
    Shader*& Add(const Key& key, Shader* shader) {
        last_ = &*map_.emplace(Bytes(key), shader).first;
        return last_->second;
    }
    bool Empty() const { return map_.empty(); }
    // Every shader released and forgotten, the last one looked up too.
    void Clear() {
        last_ = nullptr;
        for (auto& e : map_)
            if (e.second) e.second->Release();
        map_.clear();
    }

private:
    struct Bytes {
        unsigned char bytes[sizeof(Key)];
        explicit Bytes(const Key& key) { memcpy(bytes, &key, sizeof key); }
        bool operator==(const Bytes& o) const { return !memcmp(bytes, o.bytes, sizeof bytes); }
    };
    struct Hash {
        size_t operator()(const Bytes& k) const {
            uint32_t h = 0;
            for (size_t i = 0; i < sizeof k.bytes; i += 4) {
                uint32_t w = 0;
                memcpy(&w, k.bytes + i, sizeof k.bytes - i < 4 ? sizeof k.bytes - i : 4);
                h = (h ^ w) * 0x9E3779B1u;
                h ^= h >> 15;
            }
            return h;
        }
    };
    using Map = std::unordered_map<Bytes, Shader*, Hash>;
    Map map_;
    typename Map::value_type* last_ = nullptr;  // (an unordered_map's elements stay where they are)
};

}  // namespace dd2d9
