#pragma once

#include <string>
#include <memory>
#include <sstream>
#include <iostream>

namespace globe
{

enum class LogLevel
{
    Debug,
    Info,
    Warning,
    Error,
    Critical
};

// Abstract logging interface
class ILogger
{
public:
    virtual ~ILogger() = default;

    virtual void log(LogLevel level, const std::string& message) = 0;
    virtual void setLevel(LogLevel minLevel) = 0;

    void debug(const std::string& msg) { log(LogLevel::Debug, msg); }
    void info(const std::string& msg) { log(LogLevel::Info, msg); }
    void warning(const std::string& msg) { log(LogLevel::Warning, msg); }
    void error(const std::string& msg) { log(LogLevel::Error, msg); }
    void critical(const std::string& msg) { log(LogLevel::Critical, msg); }
};

// Console logger implementation
class ConsoleLogger : public ILogger
{
private:
    LogLevel minLevel_ = LogLevel::Info;

    const char* levelToString(LogLevel level) const {
        switch (level)
        {
            case LogLevel::Debug: return "[DEBUG]";
            case LogLevel::Info: return "[INFO]";
            case LogLevel::Warning: return "[WARN]";
            case LogLevel::Error: return "[ERROR]";
            case LogLevel::Critical: return "[CRITICAL]";
        }
        return "[UNKNOWN]";
    }

public:
    void log(LogLevel level, const std::string& message) override {
        if (level >= minLevel_)
        {
            std::cout << levelToString(level) << " " << message << std::endl;
        }
    }

    void setLevel(LogLevel minLevel) override {
        minLevel_ = minLevel;
    }
};

// Null logger for testing
class NullLogger : public ILogger
{
public:
    void log(LogLevel, const std::string&) override {}
    void setLevel(LogLevel) override {}
};

} // namespace globe