#pragma once

#include "vcam/camera_modifiers.hpp"
#include "vcam/ipc_protocol.hpp"

namespace vcam {

inline void applyDeviceControls(CameraModifierChain& chain, CameraModifierParams device, bool hold,
                                const IpcPosePacket& packet, bool tcpConnected) noexcept {
  if (!tcpConnected) {
    for (size_t i = 0; i < device.axisScale.size(); ++i) {
      device.axisScale[i] *= packet.axisScale[i];
    }
    if (packet.posCutoff > 0) {
      device.posMinCutoff = packet.posCutoff;
    }
    if (packet.rotCutoff > 0) {
      device.rotMinCutoff = packet.rotCutoff;
    }
    device.killRoll = device.killRoll || (packet.flags & kKillRoll);
    hold = hold || (packet.flags & kHold);
  }
  device.localFlight = device.localFlight || (packet.flags & kLocalFlight);
  device.joystickMove = packet.joystickMove;
  device.joystickLook = packet.joystickLook;
  chain.params = device;
  chain.setHold(hold);
}

} // namespace vcam
