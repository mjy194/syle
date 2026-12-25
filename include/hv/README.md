# Hypervisor C++ interfaces

Four headers form the C++ boundary. [hv.hpp](hv.hpp) provides the backend factory
and capabilities. [domain.hpp](domain.hpp) owns membership and exposes the revocable
`domain::slat_view`. [vp.hpp](vp.hpp) defines execution and register operations.
[hv_types.hpp](hv_types.hpp) supplies shared values and platform callbacks.

Use `hv::create_domain`, `domain::init_slat` and `domain::create_vp` in that order.
The domain owns fixed VP slots, SLAT backing and optional GPA breakpoints.
`get_vp` is a non-owning management lookup. VM execution pins membership through
exit consumption. Detach VM borrowers and destroy VPs before closing the domain.
For explicit CPU activation, pair `enable_on_cpu()` and `disable_on_cpu()` on
the same `hv` instance. A failed VMX enable can still hold a page if rollback
failed. Retry `disable_on_cpu()` on that instance and CPU. It returns
`invalid_state` if the instance has no cleanup obligation for that CPU.
Check `shutdown_backend()` for `busy` and retain the owner for retry.
The C ABI remains `<syle/hv.h>` and `<syle/guest_control.h>`.
