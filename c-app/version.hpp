#pragma once
// The product version deliberately has six components. CMake's PROJECT_VERSION
// accepts at most four, so this header is the authoritative displayed version.
#define RNGSEED_VERSION "4.2.0.66.69.31416\u0305"
#define RNGSEED_WIDEN_INNER(x) L##x
#define RNGSEED_WIDEN(x) RNGSEED_WIDEN_INNER(x)
#define RNGSEED_VERSION_W RNGSEED_WIDEN(RNGSEED_VERSION)
