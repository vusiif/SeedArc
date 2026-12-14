#pragma once

#include "seedarc/error.hpp"

#include <exception>
#include <expected>
#include <new>
#include <string>
#include <type_traits>

namespace seedarc::experimental::solid {

// An exception leaving a worker thread's function calls std::terminate (review 2026-12-14 C4).
// Worker steps run through this, so that one becomes an Error the pool reports like any other:
// std::bad_alloc is resource_limit, any other std::exception io_error. `step` returns
// std::expected<T, Error>.
template <class Step>
std::invoke_result_t<Step &> catching(const char *what, Step &&step) noexcept {
    try {
        return step();
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, std::string{"out of memory "} + what});
    } catch (const std::exception &e) {
        return std::unexpected(Error{ErrorCode::io_error, std::string{what} + ": " + e.what()});
    }
}

} // namespace seedarc::experimental::solid
