#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace fps::core {

// Fixed-capacity contiguous pool: zero heap allocations during combat loops.
template <typename T>
class ObjectPool {
public:
    explicit ObjectPool(size_t capacity = 64) {
        Reserve(capacity);
    }

    void Reserve(size_t capacity) {
        m_items.resize(capacity);
        m_active.assign(capacity, 0);
        m_activeCount = 0;
    }

    void Clear() {
        std::fill(m_active.begin(), m_active.end(), 0);
        m_activeCount = 0;
    }

    // Acquires a free slot; returns nullptr if pool is exhausted.
    T* Acquire() {
        for (size_t i = 0; i < m_active.size(); ++i) {
            if (m_active[i] == 0) {
                m_active[i] = 1;
                ++m_activeCount;
                m_items[i] = T{};
                return &m_items[i];
            }
        }
        return nullptr;
    }

    void ReleaseAt(size_t index) {
        if (index < m_active.size() && m_active[index] != 0) {
            m_active[index] = 0;
            --m_activeCount;
        }
    }

    template <typename Fn>
    void ForEachActive(Fn&& fn) {
        for (size_t i = 0; i < m_items.size(); ++i) {
            if (m_active[i] != 0) {
                if (!fn(m_items[i])) {
                    m_active[i] = 0;
                    --m_activeCount;
                }
            }
        }
    }

    template <typename Fn>
    void ForEachActiveConst(Fn&& fn) const {
        for (size_t i = 0; i < m_items.size(); ++i) {
            if (m_active[i] != 0) {
                fn(m_items[i]);
            }
        }
    }

    [[nodiscard]] size_t GetActiveCount() const { return m_activeCount; }
    [[nodiscard]] size_t GetCapacity() const { return m_items.size(); }

private:
    std::vector<T> m_items;
    std::vector<uint8_t> m_active;
    size_t m_activeCount = 0;
};

} // namespace fps::core
