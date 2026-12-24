#ifndef LYN_LANG_H
#define LYN_LANG_H

/* What differs between the languages that share this core: the two ends of their file names (both mean the same; new files
 * get the first unless lyn.json says "extension"), the command. */
#define LYN_EXT_NAME       "lynroc"           /* as "extension" in lyn.json has them: without the dot */
#define LYN_EXT_SHORT_NAME "lroc"
#define LYN_EXT            "." LYN_EXT_NAME
#define LYN_EXT_SHORT      "." LYN_EXT_SHORT_NAME
#define LYN_TOOL           "lynroc"
#define LYN_FILES_UPPER    false              /* do the files of pages begin with a capital? */

#endif
