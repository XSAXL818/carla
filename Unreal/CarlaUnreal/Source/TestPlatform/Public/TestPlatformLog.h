#pragma once

#include "CoreMinimal.h"
#include "Logging/LogMacros.h"

/**
 * The test platform's log category.
 *
 * Declared in a header because the platform is several translation units now
 * (the module, the route hint actor, ...) and a static category per file would
 * split the one stream an operator greps for "platform did X".
 */
TESTPLATFORM_API DECLARE_LOG_CATEGORY_EXTERN(LogTestPlatform, Log, All);
