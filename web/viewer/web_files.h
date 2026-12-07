#pragma once

// Game files for the renderer in the browser: an fvr_file_provider over the
// page's file store. The store is JavaScript (web/viewer/files.js): the
// player's own files kept in the browser (OPFS), or a folder served over
// HTTP for tests. Calls come from the renderer's threads (workers), where
// the store reads synchronously.

#include <foreverviewer/render.h>

#include <string>

namespace fvweb {

const fvr_file_provider &WebFiles();

// A file a map links by URL (a custom sign, its mod, a car skin), at its
// game path in the downloads: the store fetches it through the site's relay
// unless the player's files hold it. Whether it is there now.
bool LinkFile(const std::string &path, const std::string &url);

}  // namespace fvweb
