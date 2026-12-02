extern "C" volatile unsigned probe_calls;

struct dynamic_global {
    dynamic_global() noexcept { probe_calls = 7; }
};
dynamic_global unsupported_global;
