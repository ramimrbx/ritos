/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RIT_USER_PROFILE_H
#define RIT_USER_PROFILE_H

/*
 * The account the desktop runs as. The build sets the name
 * (make USER_NAME=...); every per-user path is derived from it here, so no
 * program spells out a home folder of its own.
 */

#ifndef RITOS_USER_NAME
#define RITOS_USER_NAME "ramim"
#endif

#define RITOS_HOME            "/users/" RITOS_USER_NAME
#define RITOS_HOME_DESKTOP    RITOS_HOME "/desktop/"
#define RITOS_HOME_LAUNCHER   RITOS_HOME "/launcher/"
#define RITOS_HOME_DOCUMENTS  RITOS_HOME "/documents/"
#define RITOS_APPEARANCE_FILE RITOS_HOME "/configuration/appearance.txt"

#endif
