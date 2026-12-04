#ifndef SYLE_HV_SVM_BACKEND_HPP
#define SYLE_HV_SVM_BACKEND_HPP

#include "../backend_ops.hpp"
#include "vmcb.h"

namespace syle {

    /* Static AMD-V (SVM) backend descriptor (constinit, zero heap/RTTI). */
    [[nodiscard]] const hv_backend_ops &svm_backend_ops() noexcept;

}  // namespace syle
#endif /* SYLE_HV_SVM_BACKEND_HPP */
