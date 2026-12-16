# Hypervisor C++ interfaces

Four headers form the C++ boundary: hv.hpp for the factory and capabilities,
hvm.hpp for each guest domain and its generation-checked memory view,
hvcpu.hpp for execution and state, and hv_types.hpp for shared values.

Stage-2 roots, backend policies, passthrough primitives, and internal storage
remain in the implementation. No separate public MMU or hvdev header is
required. The C ABI remains <syle/hv.h> and <syle/guest_control.h>.
