# Hypervisor C++ interfaces

Four headers form the C++ boundary. [hv.hpp](hv.hpp) provides the backend factory
and capabilities. [domain.hpp](domain.hpp) owns membership and exposes the revocable
`domain::slat_view`. [vp.hpp](vp.hpp) defines execution and register operations.
[hv_types.hpp](hv_types.hpp) supplies shared values and platform callbacks.

Use `hv::create_domain`, `domain::init_slat` and `domain::create_vp` in that order.
`init_slat(bits, tables, control, policy)` requires a trusted `domain::mapping_policy`.
The management owner supplies `memmgr::policy(vm_id)` and serializes changes to
the grant table. Keep the manager and its immutable page arrays alive through
successful domain close. Authorize a grant at its GPA before mapping it. To share
it, bind the recipient first and grant a subset of the owner's permissions.
The cache type is fixed. `hv_mmu_rc::denied` indicates a policy refusal before
that SLAT operation changed any leaf. A partially installed scatter region still
requires explicit cleanup. A successful unmap alone does not release a grant.

`host_ops::has_iommu` is a capability snapshot. The kernel PCI service owns
configuration access, DMA operations and per-device admission checks.

The domain owns fixed VP slots, SLAT backing and optional GPA breakpoints.
`get_vp` is a non-owning management lookup. VM execution pins membership through
exit consumption. Detach VM borrowers and destroy VPs before closing the domain.
For explicit CPU activation, pair `enable_on_cpu()` and `disable_on_cpu()` on
the same `hv` instance. A failed VMX enable can still hold a page if rollback
failed. Retry `disable_on_cpu()` on that instance and CPU. It returns
`invalid_state` if the instance has no cleanup obligation for that CPU.
Check `shutdown_backend()` for `busy` and retain the owner for retry.
The C ABI remains `<syle/hv.h>` and `<syle/guest_control.h>`.
