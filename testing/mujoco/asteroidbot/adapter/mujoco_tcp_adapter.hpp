#pragma once

#include "asteroid/hardware/capabilities.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace asteroid::hardware {

class MujocoTcpAdapter final : public HardwareAdapter {
public:
    ~MujocoTcpAdapter() override;

    MujocoTcpAdapter(const MujocoTcpAdapter&) = delete;
    MujocoTcpAdapter& operator=(const MujocoTcpAdapter&) = delete;

    static std::unique_ptr<MujocoTcpAdapter> connect(
        const std::string& host, std::uint16_t port, HardwareError& error);

    const CapabilitySet& capabilities() const override;
    HardwareError read_joint_state(JointState& state) override;
    HardwareError read_gripper_state(GripperState& state) override;
    HardwareError command_joint_targets(const JointCommand& command) override;
    HardwareError command_gripper(const GripperCommand& command) override;
    HardwareError read_camera_frame(CameraFrame& frame) override;

private:
    explicit MujocoTcpAdapter(int socket_fd);

    bool request(std::uint16_t message_type, std::vector<std::uint8_t>& body,
                 HardwareError& error, const std::vector<std::uint8_t>& payload = {});
    bool load_capabilities(HardwareError& error);

    int socket_fd_;
    CapabilitySet capabilities_;
};

}  // namespace asteroid::hardware
