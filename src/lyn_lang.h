#ifndef LYN_LANG_H
#define LYN_LANG_H

/* What differs between the languages that share this core: the two ends of their file names (both mean the same; new files
 * get the first unless lyn.json says "extension"), the command. */
#define LYN_EXT_NAME       "lynroc"           /* as "extension" in lyn.json has them: without the dot */
#define LYN_EXT_SHORT_NAME "lroc"
#define LYN_EXT            "." LYN_EXT_NAME
#define LYN_EXT_SHORT      "." LYN_EXT_SHORT_NAME
#define LYN_TOOL           "lynroc"
/* What the compiler writes in the cache folder (lyn_clear.c says how to read it). A new name there belongs in this list:
 * `clear` deletes nothing else in a folder that the app shares with others. */
#define LYN_CACHE_NAMES "bin/app_#_*.*", "bin/new_%_#.*", "gen/*.roc\n## Made by lynroc", "platform/targets/*/bridge.o", \
    "platform/Auth.roc", "platform/Cache.roc", "platform/Db.roc", "platform/Env.roc", "platform/Host.roc", "platform/Html.roc", "platform/Http.roc", \
    "platform/Live.roc", "platform/Lx.roc", "platform/Lyn.roc", "platform/LynCrypto.roc", "platform/Mail.roc", "platform/Queue.roc", "platform/State.roc", \
    "platform/Storage.roc", "platform/Val.roc", "platform/main.roc"
#define LYN_FILES_UPPER    false              /* do the files of pages begin with a capital? */

#endif
