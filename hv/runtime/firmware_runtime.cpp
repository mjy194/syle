/* Freestanding C++20 UEFI platform runtime assembly.
 * Composes the modular platform runtime layers in strict dependency order
 * while keeping Guest OS build-profile selection strictly outside hvpp/. */

#include "host_bridge.hpp"
#include "platform_devices.hpp"
#include "nested_platform.hpp"
#include "platform_irq.hpp"
#include "smp_runtime.hpp"
#include "bsp_platform.hpp"
#include "firmware_entry.hpp"
