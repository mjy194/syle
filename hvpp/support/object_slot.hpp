#ifndef SYLE_CORE_OBJECT_SLOT_HPP
#define SYLE_CORE_OBJECT_SLOT_HPP
#include <new>
#include <utility>

namespace syle::detail {
    /* Stable, explicitly constructed storage. Empty slots introduce no dependency
     * on T's implementation; only the assembly path constructs/destroys T. */
    template <class T>
    class object_slot final {
        public:
            object_slot() noexcept = default;

            ~object_slot() noexcept {
                if (_object)
                    __builtin_trap();
            }

            object_slot(const object_slot &) = delete;
            object_slot &operator=(const object_slot &) = delete;

            T *get() noexcept {
                return _object;
            }

            const T *get() const noexcept {
                return _object;
            }

            template <class... Args>
            T &construct(Args &&...args) noexcept {
                if (_object)
                    __builtin_trap();
                _object = ::new (static_cast<void *>(_storage)) T(std::forward<Args>(args)...);
                _destroy = [](T *value) noexcept {
                    value->~T();
                };
                return *_object;
            }

            void reset() noexcept {
                if (_object)
                    _destroy(_object);
                _object = nullptr;
                _destroy = nullptr;
            }

        private:
            alignas(T) unsigned char _storage[sizeof(T)]{};
            T *_object{};
            void (*_destroy)(T *) noexcept {};
    };
}  // namespace syle::detail
#endif
