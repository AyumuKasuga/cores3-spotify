#pragma once

// Finds UPnP and Cast receivers on the local network, on its own task.
#include "Lan.h"

#include <memory>

bool startDiscovery();
void stopDiscovery();
// The next receiver that answered, or null. Receivers are reported again on every round.
std::unique_ptr<Service> nextService();
