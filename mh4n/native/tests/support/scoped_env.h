#pragma once

#include <cstdlib>
#include <string>

namespace mh4n::test {

// Set a renderer option before creating a device and restore it after teardown.
class ScopedEnv {
public:
    ScopedEnv(const char* name, const char* value) : name_(name) {
        if (const char* current = std::getenv(name)) {
            had_ = true;
            old_ = current;
        }
        Set(value);
    }
    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;
    ~ScopedEnv() { Set(had_ ? old_.c_str() : nullptr); }

private:
    void Set(const char* value) const {
#if defined(_WIN32)
        _putenv_s(name_.c_str(), value != nullptr ? value : "");
#else
        if (value != nullptr) {
            setenv(name_.c_str(), value, 1);
        } else {
            unsetenv(name_.c_str());
        }
#endif
    }
    std::string name_, old_;
    bool had_ = false;
};

}  // namespace mh4n::test
