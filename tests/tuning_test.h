#ifndef VELOSCROLL_TUNING_TEST_H
#define VELOSCROLL_TUNING_TEST_H

// Shared fixture for the veloscroll-tuning-helper unit tests (test_tuning_helper_units.cpp).
// A clean daemon slate + fresh helper measurement state before and after every test (port of the
// autouse reset_helper_state fixture, which also depends on the vs fixture's global restore).

#include "testutil.h"
#include "tuning/tuning.h"

namespace vstest {
namespace tuning {

class TuningTest : public ::testing::Test {
protected:
    void SetUp() override {
        veloscroll::resetDaemon();
        veloscroll::tuning::resetState();
    }
    void TearDown() override {
        veloscroll::tuning::resetState();
        veloscroll::resetDaemon();
    }
};

}  // namespace tuning
}  // namespace vstest

#endif  // VELOSCROLL_TUNING_TEST_H
