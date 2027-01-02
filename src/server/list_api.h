#pragma once
#include "server/http.h"  // first: it must come before windows.h

namespace lazy {

class Catalog;

// Playlists, favourites and the history.
void listRoutes(httplib::Server& http, Catalog& catalog);
// Playlist files, and clearing the history. Only for the host's own port.
void listHostRoutes(httplib::Server& http, Catalog& catalog);

}  // namespace lazy
