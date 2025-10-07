#pragma once

#include <variant>
#include <string>
#include <stdexcept>

namespace globe {

// Error types
enum class ErrorCode {
    Success,
    NetworkError,
    DiskIOError,
    ImageDecodeError,
    OpenGLError,
    InvalidParameter,
    ResourceNotFound,
    OutOfMemory,
    ThreadError
};

struct Error {
    ErrorCode code;
    std::string message;
    std::string context;
    
    Error(ErrorCode c, std::string msg, std::string ctx = "")
        : code(c), message(std::move(msg)), context(std::move(ctx)) {}
};

// Result type for error handling (similar to std::expected in C++23)
template<typename T>
class Result {
private:
    std::variant<T, Error> data_;
    
public:
    Result(T value) : data_(std::move(value)) {}
    Result(Error error) : data_(std::move(error)) {}
    
    bool isOk() const { return std::holds_alternative<T>(data_); }
    bool isError() const { return std::holds_alternative<Error>(data_); }
    
    const T& value() const {
        if (isError()) {
            throw std::runtime_error("Attempted to access value of error Result");
        }
        return std::get<T>(data_);
    }
    
    T& value() {
        if (isError()) {
            throw std::runtime_error("Attempted to access value of error Result");
        }
        return std::get<T>(data_);
    }
    
    const Error& error() const {
        if (isOk()) {
            throw std::runtime_error("Attempted to access error of ok Result");
        }
        return std::get<Error>(data_);
    }
    
    // Unwrap or provide default
    T valueOr(T defaultValue) const {
        return isOk() ? value() : std::move(defaultValue);
    }
    
    // Transform if ok
    template<typename F>
    auto map(F&& func) -> Result<decltype(func(std::declval<T>()))> {
        using U = decltype(func(std::declval<T>()));
        if (isOk()) {
            return Result<U>(func(value()));
        }
        return Result<U>(error());
    }
};

// Specialization for void
template<>
class Result<void> {
private:
    std::variant<std::monostate, Error> data_;
    
public:
    Result() : data_(std::monostate{}) {}
    Result(Error error) : data_(std::move(error)) {}
    
    bool isOk() const { return std::holds_alternative<std::monostate>(data_); }
    bool isError() const { return std::holds_alternative<Error>(data_); }
    
    const Error& error() const {
        if (isOk()) {
            throw std::runtime_error("Attempted to access error of ok Result");
        }
        return std::get<Error>(data_);
    }
};

} // namespace globe