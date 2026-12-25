# Changes for existing apps

## 0.2.1

- **Security: a zero character in a text cut the page off.** Whoever could store a text, such as a comment, could hide everything behind it from all visitors, buttons too: Lyn's server took the page as ended there. Now the character is left out when a page is made. Nothing to change in an app.

## 0.2.0

- **`lynroc clear` never deletes the app.** With a `cache` in `lyn.json` that is the app's own folder, or has something of the app in
  it, it deletes nothing and says so. In a folder that others use too, only the files that Lyn made go.
- **A folder without an app is refused** by `serve`, `check`, `migrate` and the others: one that has no `lyn.json` in it or above it, and no source files in `ui/` or `src/`. For an app that is laid out in another way and has no `lyn.json`, make one with `{}` in it.
- **A built app runs in production** when neither `APP_ENV` nor `LYN_ENV` is set, and doesn't start without `APP_KEY` then. It ran in development before. `APP_ENV=development` brings that back.
- **An option that a command doesn't know is an error**, and so is one word too many. They were ignored before.
- **`lynroc new` wants an empty folder** and makes an app with a sign-in; `--minimal` makes one without.
- **Studio's "Create CRUD" for the table of the accounts** makes a page for the role `admin`. An unknown type of a field is an error; it was text before.
- `.gitignore` of a new app names `build/`. In an older one, add the line `/build/`: what `lynroc build` makes, and the database that the built app keeps there, don't belong into git.
