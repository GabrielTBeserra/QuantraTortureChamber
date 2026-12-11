#pragma once

#include <quantra/types.hpp>
#include <exception>
#include <iostream>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <cstdint>

namespace quantra {

using EventId = uint64_t;

class EventBus {
public:
    EventId listen(const std::string& event, EventListener listener) {
        std::lock_guard<std::mutex> lock(mutex_);
        EventId id = ++next_id_;
        listeners_[event].emplace_back(id, std::move(listener));
        return id;
    }

    void unlisten(EventId id) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& [event, list] : listeners_) {
            for (auto it = list.begin(); it != list.end(); ++it) {
                if (it->first == id) {
                    list.erase(it);
                    return;
                }
            }
        }
    }

    void emit(const std::string& event, const json& payload) {
        std::vector<EventListener> callbacks;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = listeners_.find(event);
            if (it != listeners_.end()) {
                for (const auto& [id, cb] : it->second) {
                    callbacks.push_back(cb);
                }
            }
        }
        for (const auto& cb : callbacks) {
            try {
                cb(payload);
            } catch (const std::exception& e) {
                std::cerr << "[Quantra] Event listener threw for '" << event << "': " << e.what() << "\n";
            } catch (...) {
                std::cerr << "[Quantra] Event listener threw unknown exception for '" << event << "'\n";
            }
        }
    }

private:
    std::mutex mutex_;
    EventId next_id_ = 0;
    std::unordered_map<std::string, std::vector<std::pair<EventId, EventListener>>> listeners_;
};

} // namespace quantra
