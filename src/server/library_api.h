#pragma once
#include "server/http.h"  // first: it must come before windows.h

namespace lazy {

class Catalog;

// Browsing the library, and covers.
void libraryRoutes(httplib::Server& http, Catalog& catalog);
// Music folders and found covers. Only for the host's own port.
void libraryHostRoutes(httplib::Server& http, Catalog& catalog);

}  // namespace lazy
