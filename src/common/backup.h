#ifndef VELOSCROLL_BACKUP_H
#define VELOSCROLL_BACKUP_H

#include <string>
#include <vector>
#include "errors.h"

namespace veloscroll {

// Copy `path` to `path + ".bak-" + <timestamp>`; returns the backup path.
// `microseconds=true` -> %Y%m%d-%H%M%S%f (preset, 8-6-6); false -> %Y%m%d-%H%M%S (seed, 8-6).
std::string createBackup(const std::string& path, bool microseconds);

// Keep only the newest `maxBackups` files named `<basename>.bak-*` next to path;
// returns the deleted basenames (oldest first). -1 = unlimited, 0 = no-op (disabled).
// Throws OpError if maxBackups < -1 or a delete fails.
std::vector<std::string> pruneBackups(const std::string& path, int maxBackups);

// The "deleted because MAX_BACKUPS=N keeps only the newest N backup(s)" note.
std::string prunedNote(const std::vector<std::string>& pruned, int maxBackups);

} // namespace veloscroll

#endif // VELOSCROLL_BACKUP_H
