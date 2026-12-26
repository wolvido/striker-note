#pragma once
#include <shared_mutex>

// Windows can deny a directory rename while a descendant handle is open,
// even with FILE_SHARE_DELETE. Hold only for the handle lifetime, never
// for indexing, parsing, or an entire vault scan.
inline std::shared_mutex vaultHandles;
