#include "WindowsBackend.hpp"

namespace rec {
    std::unique_ptr<Backend> createBackend() { return std::make_unique<WindowsBackend>(); }
}
