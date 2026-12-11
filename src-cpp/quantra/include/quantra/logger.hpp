#pragma once

#include <string>
#include <iostream>
#include <fstream>
#include <mutex>
#include <cstdlib>

namespace quantra {

enum class LogLevel { Debug, Info, Warn, Error };

class Logger {
public:
    static Logger& instance() {
        static Logger inst;
        return inst;
    }

    void set_level(LogLevel level) { level_ = level; }

    void set_file(const std::string& path) {
        std::lock_guard<std::mutex> lock(mutex_);
        file_.open(path, std::ios::app);
    }

    void set_verbose(bool v) { verbose_ = v; }

    void log(LogLevel level, const std::string& msg) {
        if (level < level_ && !(verbose_ && level == LogLevel::Debug)) return;
        static const char* names[] = {"DEBUG", "INFO", "WARN", "ERROR"};
        std::string line = std::string("[Quantra ") + names[static_cast<int>(level)] + "] " + msg;
        std::lock_guard<std::mutex> lock(mutex_);
        std::cerr << line << "\n";
        if (file_.is_open()) {
            file_ << line << "\n";
            file_.flush();
        }
    }

    void debug(const std::string& m) { log(LogLevel::Debug, m); }
    void info(const std::string& m) { log(LogLevel::Info, m); }
    void warn(const std::string& m) { log(LogLevel::Warn, m); }
    void error(const std::string& m) { log(LogLevel::Error, m); }

private:
    Logger() {
        if (const char* f = std::getenv("QUANTRA_LOG_FILE")) {
            file_.open(f, std::ios::app);
        }
        if (const char* v = std::getenv("QUANTRA_VERBOSE")) {
            verbose_ = v[0] != '\0' && v[0] != '0';
        }
    }

    LogLevel level_ = LogLevel::Info;
    bool verbose_ = false;
    std::ofstream file_;
    std::mutex mutex_;
};

inline Logger& log() { return Logger::instance(); }

} // namespace quantra
