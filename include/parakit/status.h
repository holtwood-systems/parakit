#pragma once

#include <string>
#include <utility>

namespace parakit {

enum class StatusCode {
    ok,
    cancelled,
    error,
};

class Status {
   public:
    Status() = default;
    Status(StatusCode code, std::string message) : code_(code), message_(std::move(message)) {}

    [[nodiscard]] static auto ok() -> Status {
        return {};
    }

    [[nodiscard]] static auto cancelled(std::string message = {}) -> Status {
        return {StatusCode::cancelled, std::move(message)};
    }

    [[nodiscard]] static auto error(std::string message) -> Status {
        return {StatusCode::error, std::move(message)};
    }

    [[nodiscard]] auto code() const noexcept -> StatusCode {
        return code_;
    }
    [[nodiscard]] auto message() const noexcept -> const std::string& {
        return message_;
    }
    [[nodiscard]] explicit operator bool() const noexcept {
        return code_ == StatusCode::ok;
    }

   private:
    StatusCode code_ = StatusCode::ok;
    std::string message_;
};

}  // namespace parakit
