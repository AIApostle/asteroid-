#include "asteroid/safety/motion_validator.hpp"

#include <cassert>

namespace {

asteroid::hardware::JointState make_state() {
    return {1, 9'900'000'000ULL, "base", {"shoulder", "elbow"},
            {0.2, -0.4}, {0.0, 0.1}};
}

asteroid::safety::SafetyPolicy make_policy() {
    return {500'000'000ULL, 250'000'000ULL,
            {{"shoulder", -1.0, 1.0, 1.0, 2.0},
             {"elbow", -1.5, 1.5, 1.5, 3.0}}};
}

asteroid::safety::MotionRequest make_request() {
    return {1, 42, 9'950'000'000ULL, 1'000'000'000ULL,
            {"shoulder", "elbow"}, {0.3, -0.3}, {0.1, 0.1}};
}

asteroid::safety::SafetyContext make_context() {
    return {10'000'000'000ULL, true, false, true};
}

}  // namespace

int main() {
    using asteroid::safety::RejectionCode;

    auto policy = make_policy();
    auto state = make_state();
    auto request = make_request();
    auto context = make_context();
    assert(!asteroid::safety::validate_motion_request(policy, state, request, context));

    context.motion_request_authorized = false;
    assert(asteroid::safety::validate_motion_request(policy, state, request, context).code ==
           RejectionCode::unauthorized);
    context = make_context();

    context.emergency_stop_active = true;
    assert(asteroid::safety::validate_motion_request(policy, state, request, context).code ==
           RejectionCode::emergency_stop);
    context = make_context();

    request.target_position_rad[0] = 1.1;
    assert(asteroid::safety::validate_motion_request(policy, state, request, context).code ==
           RejectionCode::position_limit);
    request = make_request();

    request.target_velocity_rad_per_sec[0] = 1.1;
    assert(asteroid::safety::validate_motion_request(policy, state, request, context).code ==
           RejectionCode::velocity_limit);
    request = make_request();

    request.trajectory_duration_ns = 100'000'000ULL;
    request.target_velocity_rad_per_sec[0] = 0.5;
    assert(asteroid::safety::validate_motion_request(policy, state, request, context).code ==
           RejectionCode::acceleration_limit);
    request = make_request();

    request.created_time_monotonic_ns = 9'000'000'000ULL;
    assert(asteroid::safety::validate_motion_request(policy, state, request, context).code ==
           RejectionCode::stale_request);
    request = make_request();

    state.sample_time_monotonic_ns = 9'000'000'000ULL;
    assert(asteroid::safety::validate_motion_request(policy, state, request, context).code ==
           RejectionCode::stale_state);
    state = make_state();

    state.position_rad[0] = 1.2;
    assert(asteroid::safety::validate_motion_request(policy, state, request, context).code ==
           RejectionCode::position_limit);
    state = make_state();

    state.velocity_rad_per_sec[0] = 1.1;
    assert(asteroid::safety::validate_motion_request(policy, state, request, context).code ==
           RejectionCode::velocity_limit);
    return 0;
}
