/* version.h — the firmware's version, shown by the console and the page. The build sets
 * FW_VERSION (CMakeLists.txt: the release tag, else the short commit, and "-hang" or "-debug" for
 * those builds' app; the loader's has neither); host tests get "unknown". */
#ifndef VERSION_H
#define VERSION_H
#ifndef FW_VERSION
#define FW_VERSION "unknown"
#endif
#endif
