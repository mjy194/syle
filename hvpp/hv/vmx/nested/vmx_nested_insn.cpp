#include "vmx_nested_insn.hpp"
#include "vmx_nested_glue.h"

#include "../../arch_state.h"
#include "nested_local_invept.h"
#include "nested_operand.h"
#include "vmx_nested_engine.hpp"

namespace syle::vmx {

    namespace {

        bool is_canonical(uint64_t addr) noexcept {
            const uint64_t top = addr >> 47;
            return top == 0u || top == 0x1ffffu;
        }

        bool load_next_vmcs(const vmx_nested_insn_io &io, nvmx *parked, uint64_t page, uint32_t revision) noexcept {
            if (revision != NVMX_REVISION)
                return false;
            const nvmx previous = *io.vmcs;
            if (parked) {
                *io.vmcs = *parked;
            } else {
                for (unsigned i = 0; i < io.parked_count; ++i) {
                    if (!io.parked_vmcs[i].active) {
                        parked = &io.parked_vmcs[i];
                        break;
                    }
                }
                if (!parked)
                    return false;
                nvmx fresh{};
                fresh.root = true;
                fresh.on_region = previous.on_region;
                fresh.physical_bits = previous.physical_bits;
                fresh.vmcs_region = NVMX_NONE;
                fresh.current = NVMX_NONE;
                *io.vmcs = fresh;
                if (!nested_engine::bind_cleared_region(*io.vmcs, page, false, io.ctx, io.read_ram)) {
                    *io.vmcs = previous;
                    return false;
                }
            }
            *parked = previous;
            if (io.execution) {
                vmx_nested_glue_drop_cpu(io.execution);
                vmx_nested_glue_drop_ept(io.execution);
            }
            return true;
        }

        bool handle_invvpid(const vmx_nested_insn_io &io, const nested_operand &op, uint64_t gpa,
                            const uint64_t regs[16], uint64_t flags, nvmx_result &out) noexcept {
            if (!io.caps.windows_profile)
                return false;
            uint64_t second = 0;
            if (op.ea > UINT64_MAX - 15u || !io.translate_gva(io.ctx, op.ea + 15u, false, &second))
                return false;
            uint8_t descriptor[16]{};
            unsigned first = 4096u - static_cast<unsigned>(op.ea & 4095u);
            if (first > 16u)
                first = 16u;
            if (!io.read_ram(io.ctx, gpa, descriptor, first) ||
                (first < 16u &&
                 !io.read_ram(io.ctx, second - (15u - first), descriptor + first, 16u - first)))
                return false;
            uint64_t id = 0, linear = 0;
            __builtin_memcpy(&id, descriptor, 8);
            __builtin_memcpy(&linear, descriptor + 8, 8);
            const uint64_t type = regs[op.regB];
            const bool valid =
                type <= 3u && !(id >> 16) && (type == 2u || id != 0u) && (type != 0u || is_canonical(linear));
            /* VMCS02 runs with VPID disabled; its exit already flushed all L2 linear translations. */
            out = nvmx_invept_result(io.vmcs, valid, flags);
            return true;
        }

        bool handle_invept(const vmx_nested_insn_io &io, const nested_operand &op, uint64_t gpa,
                           const uint64_t regs[16], uint64_t flags, nvmx_result &out) noexcept {
            uint64_t descriptor[2]{};
            if (!io.read_ram(io.ctx, gpa, descriptor, sizeof(descriptor)))
                return false;
            const uint64_t type = regs[op.regB];
            const enum nested_local_invept_status status =
                nested_local_invept_check_allcontexts(type, descriptor[0], descriptor[1], io.vmcs->physical_bits);
            if (status == NESTED_LOCAL_INVEPT_UNSUPPORTED)
                return false;
            out = nvmx_invept_result(io.vmcs, status == NESTED_LOCAL_INVEPT_OK, flags);
            return true;
        }

    }  // namespace

    bool execute_root_instruction(const vmx_nested_insn_io &io, uint64_t reason, uint64_t rip, uint64_t len,
                                  uint64_t qualification, uint64_t flags) noexcept {
        if (!io.vmcs || !io.vmcs_read || !io.vmcs_write || !io.gpr_read || !io.gpr_write || !io.read_ram ||
            !io.write_ram)
            return false;

        if (io.vmx_ops_counter)
            ++(*io.vmx_ops_counter);
        if (!io.l1_vmxe_active || !io.l1_ia32e || !io.l1_pic_active)
            return false;

        uint8_t bytes[15]{};
        uint64_t regs[16]{};
        nested_operand op{};

        /* Register VMREAD/VMWRITE exits identify both operands in hardware instruction-info. */
        uint64_t info = 0;
        if ((reason == 23u || reason == 25u) && !io.vmcs_read(io.ctx, 0x440eu, &info))
            return false;
        if ((reason == 23u || reason == 25u) && (info & (1u << 10)) && (len == 3u || len == 4u)) {
            uint64_t cs = 0, ar = 0, base = 0;
            if (!io.vmcs_read(io.ctx, 0x0802u, &cs) || (cs & 7u) || !io.vmcs_read(io.ctx, 0x4816u, &ar) ||
                !io.cs_identity || !io.cs_identity(io.ctx, cs, ar) || !io.vmcs_read(io.ctx, 0x6808u, &base) || base ||
                rip > UINT64_MAX - len || !is_canonical(rip + len))
                return false;
            op.op = (reason == 23u) ? NVMX_READ : NVMX_WRITE;
            op.regA = static_cast<uint8_t>((info >> 3) & 15u);
            op.regB = static_cast<uint8_t>((info >> 28) & 15u);
            if (!io.gpr_read(io.ctx, op.regB, &regs[op.regB]) || !io.gpr_read(io.ctx, op.regA, &regs[op.regA]))
                return false;
        } else {
            if (!io.fetch_insn)
                return false;
            for (unsigned i = 0; i < 16u; ++i) {
                if (!io.gpr_read(io.ctx, i, &regs[i]))
                    return false;
            }
            if (!nested_decode_operand(bytes, io.fetch_insn(io.ctx, rip, bytes), rip, regs, reason, &op) ||
                op.length != len)
                return false;
        }

        nvmx_request request{};
        request.op = op.op;
        request.flags = flags;
        uint64_t gpa = 0;
        nvmx_result result{};

        if (op.memory) {
            uint64_t mem_info = 0;
            if (!io.translate_gva || !io.vmcs_read(io.ctx, 0x440eu, &mem_info) ||
                !nested_memory_exit_matches(mem_info, qualification, regs, op.ea) ||
                !io.translate_gva(io.ctx, op.ea, (op.op == NVMX_PTRST || op.op == NVMX_READ), &gpa))
                return false;

            if (op.op == NVMX_INVVPID) {
                if (!handle_invvpid(io, op, gpa, regs, flags, result))
                    return false;
            } else if (op.op == NVMX_INVEPT) {
                if (!handle_invept(io, op, gpa, regs, flags, result))
                    return false;
            } else if (op.op != NVMX_PTRST && op.op != NVMX_READ) {
                if (!io.read_ram(io.ctx, gpa, &request.operand, 8u))
                    return false;
                if (!(request.operand & 4095u) && io.ram_range && io.ram_range(io.ctx, request.operand, 4096u)) {
                    if (io.other_cpu_owns_region && io.other_cpu_owns_region(io.ctx, request.operand))
                        return false;
                    if (!io.read_ram(io.ctx, request.operand, &request.region_revision, 4u))
                        return false;
                    nvmx *parked = nested_engine::find_parked(io.parked_vmcs, io.parked_count, request.operand);

                    /* VMCLEAR on an inactive page preserves the current VMCS and its VMCS02. */
                    if (op.op == NVMX_CLEAR && io.vmcs->root && (io.vmcs->active || parked) &&
                        request.operand != io.vmcs->current && request.operand != io.vmcs->on_region) {
                        if (parked) {
                            if (!nested_engine::save_cleared_region(request.operand, parked->fields, io.ctx,
                                                                    io.write_ram))
                                return false;
                            *parked = nvmx{};
                        } else {
                            uint64_t tag = 0;
                            if (!io.read_ram(io.ctx, request.operand + 8u, &tag, sizeof(tag)))
                                return false;
                            if (tag != SYLE_VMX_CLEARED_VMCS12_TAG) {
                                const uint64_t empty[NVMX_FIELDS]{};
                                if (!nested_engine::save_cleared_region(request.operand, empty, io.ctx, io.write_ram))
                                    return false;
                            }
                        }
                        return io.vmcs_write(io.ctx, 0x6820u, flags & ~UINT64_C(0x8d5)) &&
                               io.vmcs_write(io.ctx, 0x681eu, rip + len);
                    }

                    if (op.op == NVMX_PTRLD && io.vmcs->root && request.operand != io.vmcs->current &&
                        request.operand != io.vmcs->on_region && (io.vmcs->active || parked)) {
                        if (!load_next_vmcs(io, parked, request.operand, request.region_revision))
                            return false;
                    }
                    if (op.op == NVMX_ON && !io.vmcs->root)
                        io.vmcs->on_region = request.operand;
                    if ((op.op == NVMX_CLEAR || op.op == NVMX_PTRLD) && io.vmcs->root && !io.vmcs->active &&
                        request.operand != io.vmcs->on_region &&
                        !nested_engine::bind_cleared_region(*io.vmcs, request.operand, op.op == NVMX_CLEAR, io.ctx,
                                                            io.read_ram))
                        return false;
                } else if (op.op != NVMX_ON) {
                    return false;
                }
            }
        }

        if (op.op == NVMX_WRITE || op.op == NVMX_READ) {
            request.field = regs[op.regB];
            if (op.op == NVMX_WRITE)
                request.value = regs[op.regA];
            if (io.last_field)
                *io.last_field = request.field;
            if (io.caps.windows_profile && !io.caps.pmu_available &&
                ((request.field & ~UINT64_C(1)) == 0x2808u || (request.field & ~UINT64_C(1)) == 0x2c04u))
                request.field = UINT64_MAX;
        }

        if (op.op == NVMX_OFF) {
            for (unsigned i = 0; i < io.parked_count; ++i) {
                if (io.parked_vmcs[i].active)
                    return false;
            }
        }

        if (op.op != NVMX_INVEPT && op.op != NVMX_INVVPID)
            result = nvmx_execute(io.vmcs, request);

        if (io.caps.windows_profile && result.status == NVMX_ENTRY_REQUEST) {
            uint64_t entry = 0, exit_ctrl = 0, guest = 0, host_ctrl = 0, host_cr4 = 0;
            uint64_t required_cr4 = 0, allowed_cr4 = 0, secondary = 0, vpid = 0;
            if (!nvmx_peek(io.vmcs, 0x6c04u, &host_cr4) ||
                !nested_engine::read_capability_msr(0x488u, io.caps, required_cr4) ||
                !nested_engine::read_capability_msr(0x489u, io.caps, allowed_cr4))
                return false;
            if (!nvmx_peek(io.vmcs, 0x4012u, &entry) || !nvmx_peek(io.vmcs, 0x400cu, &exit_ctrl) ||
                !nvmx_peek(io.vmcs, 0x2808u, &guest) || !nvmx_peek(io.vmcs, 0x2c04u, &host_ctrl))
                return false;
            if (!nvmx_peek(io.vmcs, 0x401eu, &secondary) || !nvmx_peek(io.vmcs, 0u, &vpid))
                return false;
            if ((secondary & 32u) && !vpid)
                result = nvmx_entry_fail(io.vmcs, 7u, flags);
            else if (((entry & (1u << 13)) || (exit_ctrl & (1u << 12))) && !io.caps.pmu_available)
                result = nvmx_entry_fail(io.vmcs, 7u, flags);
            else if ((host_cr4 & required_cr4) != required_cr4 || (host_cr4 & ~allowed_cr4) ||
                     ((exit_ctrl & (1u << 12)) && !gpm_valid_global(host_ctrl)))
                result = nvmx_entry_fail(io.vmcs, 8u, flags);
            else if ((entry & (1u << 13)) && !gpm_valid_global(guest))
                return nvmx_failed_entry_finish(io.vmcs, 0x80000021u, 0u) && io.execution &&
                       vmx_nested_glue_reflect_host(io.execution);
        }

        if (result.status == NVMX_ENTRY_REQUEST)
            return io.execution && vmx_nested_glue_run_entry(io.execution);

        if (result.status != NVMX_SUCCESS && result.status != NVMX_FAIL_VALID && result.status != NVMX_FAIL_INVALID)
            return false;

        if (result.status == NVMX_SUCCESS) {
            if (op.op == NVMX_CLEAR &&
                !nested_engine::save_cleared_region(request.operand, io.vmcs->fields, io.ctx, io.write_ram))
                return false;
            if ((op.op == NVMX_OFF || op.op == NVMX_CLEAR) && io.execution)
                vmx_nested_glue_drop_cpu(io.execution);
            if ((op.op == NVMX_INVEPT || op.op == NVMX_OFF || op.op == NVMX_CLEAR) && io.execution)
                vmx_nested_glue_drop_ept(io.execution);
            if (op.op == NVMX_PTRST && !io.write_ram(io.ctx, gpa, &result.value, 8u))
                return false;
            if (op.op == NVMX_READ) {
                if (op.memory) {
                    if (!io.write_ram(io.ctx, gpa, &result.value, 8u))
                        return false;
                } else if (!io.gpr_write(io.ctx, op.regA, result.value)) {
                    return false;
                }
            }
        }
        return io.vmcs_write(io.ctx, 0x6820u, result.flags) && io.vmcs_write(io.ctx, 0x681eu, rip + len);
    }

    bool read_nested_msr(const vmx_nested_insn_io &io, uint32_t msr, uint64_t &value) noexcept {
        if (msr == 0x1d9u) {
            if (!io.vmcs_read || !io.vmcs_read(io.ctx, 0x2802u, &value) || value != 0u)
                return false;
            return true;
        }
        if (msr == 0x277u)
            return io.vmcs_read && io.vmcs_read(io.ctx, 0x2804u, &value);
        return nested_engine::read_capability_msr(msr, io.caps, value);
    }

}  // namespace syle::vmx

extern "C" {

bool vmx_nested_execute_root_insn(const struct vmx_nested_insn_io *io, uint64_t reason, uint64_t rip, uint64_t len,
                                  uint64_t qualification, uint64_t flags) {
    return io && syle::vmx::execute_root_instruction(*io, reason, rip, len, qualification, flags);
}

bool vmx_nested_read_msr_value(const struct vmx_nested_insn_io *io, uint32_t msr, uint64_t *value) {
    return io && value && syle::vmx::read_nested_msr(*io, msr, *value);
}

}  // extern "C"
