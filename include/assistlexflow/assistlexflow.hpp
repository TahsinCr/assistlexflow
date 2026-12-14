#ifndef ASSISTLEXFLOW_HPP
#define ASSISTLEXFLOW_HPP

#include "assistlexflow/assistlexflow.h"
#include "assistlexflow/client.hpp"
#include "assistlexflow/local_server.hpp"
#include "assistlexflow/optimizer.hpp"
#include "assistlexflow/relay.hpp"
#include "assistlexflow/system.hpp"
#include "assistlexflow/types.hpp"

#include <cstdint>

namespace assistlexflow {

inline const char * version() noexcept {
    return alf_version();
}

inline std::uint32_t abi_version() noexcept {
    return alf_abi_version();
}

} // namespace assistlexflow

#endif
