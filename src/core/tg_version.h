/*
 * BENCtagger - one place for the version number.
 *
 * The window title, the --version output and the
 * release archive names all read from here, so a release is one edit.
 */

#ifndef TG_VERSION_H
#define TG_VERSION_H

#define TG_VERSION_MAJOR 0
#define TG_VERSION_MINOR 2
#define TG_VERSION_PATCH 0

#define TG_STR2(x) #x
#define TG_STR(x)  TG_STR2(x)

#define TG_VERSION  TG_STR(TG_VERSION_MAJOR) "." TG_STR(TG_VERSION_MINOR) \
                    "." TG_STR(TG_VERSION_PATCH)

#define TG_NAME     "BENCtagger"

#endif /* TG_VERSION_H */
