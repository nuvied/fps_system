#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

namespace fps::core {

class EventBus {
public:
    template <typename EventT>
    void Subscribe(std::function<void(const EventT&)> listener) {
        auto& channel = GetOrCreateChannel<EventT>();
        channel.listeners.push_back(std::move(listener));
    }

    template <typename EventT>
    void Publish(const EventT& event) const {
        const size_t id = GetEventTypeId<EventT>();
        if (id >= m_channels.size() || !m_channels[id]) {
            return;
        }
        const auto* channel = static_cast<const Channel<EventT>*>(m_channels[id].get());
        for (const auto& fn : channel->listeners) {
            fn(event);
        }
    }

    void Clear() {
        m_channels.clear();
    }

private:
    struct IChannel {
        virtual ~IChannel() = default;
    };

    template <typename EventT>
    struct Channel final : IChannel {
        std::vector<std::function<void(const EventT&)>> listeners;
    };

    static size_t NextEventTypeId() {
        static size_t s_counter = 0;
        return s_counter++;
    }

    template <typename EventT>
    static size_t GetEventTypeId() {
        static const size_t s_id = NextEventTypeId();
        return s_id;
    }

    template <typename EventT>
    Channel<EventT>& GetOrCreateChannel() {
        const size_t id = GetEventTypeId<EventT>();
        if (id >= m_channels.size()) {
            m_channels.resize(id + 1);
        }
        if (!m_channels[id]) {
            auto ch = std::make_unique<Channel<EventT>>();
            ch->listeners.reserve(8);
            m_channels[id] = std::move(ch);
        }
        return *static_cast<Channel<EventT>*>(m_channels[id].get());
    }

    std::vector<std::unique_ptr<IChannel>> m_channels;
};

} // namespace fps::core
