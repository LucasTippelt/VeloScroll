#ifndef VELOSCROLL_ERRORS_H
#define VELOSCROLL_ERRORS_H

#include <stdexcept>
#include <string>

namespace veloscroll {

// Malformed command line (argparse-equivalent): reported to stderr, exit 2.
class UsageError : public std::runtime_error {
public:
    explicit UsageError(const std::string& msg) : std::runtime_error(msg) {}
};

// Domain error (a failed operation): reported to stderr with the tool prefix, exit 1.
class OpError : public std::runtime_error {
public:
    explicit OpError(const std::string& msg) : std::runtime_error(msg) {}
};

} // namespace veloscroll

#endif // VELOSCROLL_ERRORS_H
