# Hypervisor C++ interfaces

Four headers form the C++ boundary: hv.hpp for the factory and capabilities,
hvm.hpp for each guest domain and its generation-checked memory view,
hvcpu.hpp for execution and state, and hv_types.hpp for shared values.

HVM owns its Stage-2 memory, fixed vCPU backing, and optional GPA memory
breakpoints. vCPU execution and I/O completion stay on the individual hvcpu.
Stage-2 roots, backend policies, and passthrough primitives remain private. No separate public MMU or hvdev header is
required. The C ABI remains <syle/hv.h> and <syle/guest_control.h>.
