#pragma once

#include "Script/Runtime/Value.h"

namespace schuimm::script {

// The engine's process-wide source of non-null, non-reused entity identities.
[[nodiscard]] ObjectRef allocateEntityHandle() noexcept;

} // namespace schuimm::script
