// Installing the audio component, attaching it to playback devices and undoing both.
#pragma once
#include <string>
#include <vector>

struct Device { std::wstring guid, name; bool isDefault = false, attached = false; std::wstring position; bool enhancementsOff = false; };

std::vector<Device> listDevices();
bool componentInstalled();
bool isElevated();
// All of these need elevation. They return an empty string on success, or a message.
std::wstring attachDevice(const std::wstring& guid, const std::wstring& position /* auto, efx, mfx */);
std::wstring detachDevice(const std::wstring& guid);
std::wstring uninstallAll();
