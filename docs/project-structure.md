# Project structure and lyn.json

Every Lyn port (PHP, Go, Python, Ruby, and the rest) uses the same project layout and the same `lyn.json` keys, so a Lyn app looks the same whatever language runs it.

## The layout

`lynroc new my-app` creates:

```text
my-app/
├── lyn.json              the project's settings (below)
├── .env                  APP_ENV, a random APP_KEY, the app's name; never committed
├── .gitignore            .env, the cache, storage/, build/, dist/, *.sqlite*
├── ui/
│   ├── pages/            pages: ui/pages/index.lynroc is /, ui/pages/layout.lynroc goes around them
│   └── components/       components the pages use
├── public/               static files (images, CSS, favicon), served as they are
└── database/
    ├── app.sqlite        the SQLite database (made at the first start, not in git)
    └── migrations/       migrations, run in the order of their names
```

`--minimal` makes one page and no `"auth"` in `lyn.json`; `--api` makes `ui/api/ping.lynroc` in place of the pages. Without an option there is a sign-in: `ui/account.lynroc`, the pages `login`, `register` and `dashboard`, and the migration of the table `users`. `--saas` adds the pages `projects` and `settings` and the migration of `projects`. `--preset=saas` is the same as `--saas`. The folder has to be empty, but for what a new repository has: `.git`, `README.md`, `LICENSE` and a `.gitignore`, which gets the lines that it lacks.

What the app writes while it runs is made when it is needed: `storage/` for [files](uploads-and-storage.md), `.lyn-cache/` for what was compiled, the [cache](cache.md), `mail.log` and what [Studio](studio.md) keeps.

Other folders under `ui/` are yours. Server code that draws nothing often stands in `app/`, as in the examples: add that folder to `sources` then (`["app", "ui"]`).

## File extensions

A source file ends in `.lynroc` or in `.lroc`: `card.lynroc` and `card.lroc` are the same kind of file. Use the one you like, or both in one project. To switch, rename the files: nothing in them changes, and addresses stay the same (`ui/pages/about.lroc` is still `/about`).

`"extension"` in `lyn.json` says which one new files get (`lynroc ui:add`, Studio's UI kit and its generator). `lynroc new my-app --ext=lroc` starts an app with it. A component can't be in two files, so having both `card.lynroc` and `card.lroc` declare `Card` is an error that names both. The generators replace or refuse the file that is there, whichever extension it has.

## lyn.json

```json
{
    "name": "My App",
    "sources": ["ui"],
    "pages": "ui/pages",
    "components": "ui/components",
    "extension": "lynroc",
    "public": "public",
    "cache": ".lyn-cache",
    "navigation": "spa",
    "database": "database/app.sqlite",
    "migrations": "database/migrations",
    "auth": { "table": "users" },
    "port": 8080
}
```

Every key may be left out; the default is used then. A key with a value of the wrong kind, such as `"pages": 7`, is an error for `lynroc check`; the server says which one it is, uses the default, and the others count. Only a wrong `sources` stops the server too. Lyn says nothing about keys it doesn't know. Paths are relative to the folder `lyn.json` is in; absolute paths work too.

| Key | Meaning | Default |
|---|---|---|
| `name` | The app's name: the title of pages without one, and the Admin Console's (`<name> Admin`) | none (`Lyn Admin`) |
| `sources` | The source folders. A list, or an object as in other ports (`{"ui": ""}`); what stands beside a folder isn't used here | the whole project |
| `pages` | The pages folder; `false` for none (`# @Page("/x")` still works) | `ui/pages` |
| `components` | Where `lynroc ui:add`, Studio's UI kit and its generator put components | `ui/components` |
| `extension` | What new source files end in: `"lynroc"` or `"lroc"`. Files of both are always read | `"lynroc"` |
| `public` | Static files, served as they are (never dotfiles) | `public` |
| `cache` | What was compiled, the cache's files, `mail.log`: a folder of its own. `lynroc clear` deletes only what Lyn made in it, and nothing at all when it is a folder of the app | `.lyn-cache` |
| `navigation` | `"spa"`: links load the next page in the background and keep shared layouts alive; `"mpa"`: every link loads a whole page | `"mpa"`; new apps say `"spa"` |
| `database` | The SQLite database, or `":memory:"` | in memory |
| `migrations` | The migrations folder: `lynroc migrate`, Studio's Migrations tab | `database/migrations` |
| `port` | The port `lynroc serve` listens on unless `--port` is given | `8080` |

`"ssr"` is another name for `"mpa"`. [Commands and settings](cli.md) has the keys that not every app needs: `lang`, `auth`, `admin`, `sessionCookie`.

Other ports have a key `bootstrap` for the file that runs at the start. In Roc that is a function with `# @Init`, in any source file:

```roc
# app/Start.lynroc
# @Init
start! : {} => {}
start! = |{}| Auth.grant!("staff", ["shop.prices"])
```

`.env` is read and the database is open by then.

## Compatibility

Projects made before this layout keep working. Where lynroc finds an old name, it prints one line with the new one:

| Old | Now |
|---|---|
| `migrations/` | `database/migrations/` |
| `data/` (`storage/`, `cache/`, `mail.log` in it) | `storage/` and `.lyn-cache/` |
| `src/pages/` | `ui/pages/` |
| `"db"` in `lyn.json` | `"database"` |

A key in `lyn.json` that names the old folder (`"migrations": "migrations"`) keeps it, without the line.
