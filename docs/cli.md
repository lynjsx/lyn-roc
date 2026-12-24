# Commands and settings

## lynroc

`[dir]` is the app's folder; without it, the current one. A folder inside the app is good, too: the nearest `lyn.json` above it counts. Without one, a command says so and makes nothing. An option that a command doesn't know is an error.

| | |
|---|---|
| `lynroc new <dir> [--minimal\|--api\|--saas] [--ext=lroc]` | a new app in the [standard layout](project-structure.md), in a folder without files; it says what to type next. Without an option it has a sign-in, see [Getting started](getting-started.md#the-first-app) |
| `lynroc serve [dir] [--port N] [--host A]` | the server. While developing it follows your changes (`lynroc dev` is the same) |
| `lynroc check [dir]` | compiles everything and names every mistake with its file and line |
| `lynroc build [dir] [--out DIR]` | a folder that runs without Roc, see [below](#a-built-app) |
| `lynroc list [dir] [--json]` | pages, routes and functions, and who may use them |
| `lynroc compile <file.lynroc>` | the Roc and the JavaScript that are made from a file |
| `lynroc migrate [dir]` | runs the [migrations](database.md) that haven't run |
| `lynroc migrate:rollback [dir]` | undoes the last ones (`lynroc migrate --back` is the same) |
| `lynroc migrate:status [dir]` | which have run |
| `lynroc make:page <name> [dir]` | a new page: `about`, `shop/price-list`, `teas/[id]` |
| `lynroc make:component <Name> [dir]` | a new component |
| `lynroc make:migration <name> [dir]` | a new migration; `create_notes` makes the table `notes` |
| `lynroc make:crud <Model> [field:type ...] [dir]` | a page for a table, see [below](#makecrud) |
| `lynroc queue:work [dir] [--once]` | does the [jobs](queue-and-schedule.md) |
| `lynroc queue:stats [dir]` | counts them |
| `lynroc queue:failed [dir]` | those that failed for good, and why |
| `lynroc schedule:list [dir]` | the functions with `# @Schedule` |
| `lynroc schedule:run [dir]` | runs those that are due in this minute, once: for the system's cron, with `LYN_JOBS=off` for the server |
| `lynroc ui:list`, `lynroc ui:add <Name> [dir]`, `lynroc ui:add --all [dir]` | [ready-made components](ui-components.md) |
| `lynroc clear [dir]` | delete what was compiled: `.lyn-cache`, or what Lyn made in [another cache folder](project-structure.md#lynjson); never a file of the app |
| `lynroc lsp` | the language server for [editors](editors.md) |
| `lynroc version`, `lynroc help` | |

## make:crud

```bash
lynroc make:crud Product name:string price:float      # or --fields=name:string,price:float
lynroc migrate
```

It writes `ui/pages/products.lynroc`, which shows the rows, adds and deletes some, and a migration when there is no such table yet. For a table that is there it takes the table's columns. Types: `string`, `text`, `int`, `float`, `bool`, `date`, `datetime`. `--virtual` makes one long list in place of pages, `--force` replaces the file.

Who is signed in may open the page and call its functions. `--public` opens both to everybody. The page of the accounts (`users`, or `auth.table`) is for the role `admin` unless you say `--public`. Studio's SQL runner gives the role while you develop: `UPDATE users SET role = 'admin' WHERE email = 'you@example.com'`.

## A built app

`lynroc build my-app` makes `my-app/build/` with a program `app` and what it needs. It runs on computers with the same system and processor, without Roc and without Lyn; SQLite must be there.

```bash
cd build
export APP_KEY="$(openssl rand -hex 32)"
./app migrate
./app --port 8080
```

Keep the key: another one ends all sessions. `.env` isn't copied into the folder; one that you write there is read. A built app runs in production unless `APP_ENV` says something else. The program also knows `queue:work`, `queue:failed`, `migrate:status`, `migrate:rollback` and `schedule:run`.

## lyn.json

[Project structure](project-structure.md) has the keys that every app has: `name`, `sources`, `pages`, `components`, `extension`, `public`, `cache`, `navigation`, `database`, `migrations`, `port`. These are for some:

| | |
|---|---|
| `auth` | `{ "table": "users" }`, see [signing in](auth-and-middleware.md) |
| `admin` | `{ "title": "...", "permission": "admin.access", "autoDiscover": true, "includeAll": false }`, see [Lyn Admin](admin.md) |
| `lang` | the language of the pages; `en` |
| `sessionCookie` | the name of the cookie; `lyn_session` |

`lynroc check` names a key that is nearly one of these (`"databse"`), and a value of the wrong kind. Keys of other tools are left alone.

## .env and the environment

What is set in the environment comes before `.env`. `Env.get!("NAME", "")` reads a setting of your own.

| | |
|---|---|
| `APP_ENV` or `LYN_ENV` | `production` on a live site, `development` on yours. Any other word is taken for `production`, with one warning. Without one it is development, and production for [a built app](#a-built-app) |
| `APP_KEY` | the key for signing; 32 characters or more. Needed in production; while developing one is made up |
| `TRUSTED_PROXIES` | addresses of the web servers in front of the app, with commas between, see [security](security.md#behind-a-web-server) |
| `LYN_ADMIN_PASSWORD`, `LYN_ADMIN_PASSWORD_HASH`, `LYN_ADMIN_EMAIL`, `LYN_ADMIN_USER`, `LYN_ADMIN_TOKEN`, `LYN_ADMIN_HOSTS` | for [Lyn Admin](admin.md) |
| `LYN_STUDIO_HOSTS` | other names of this computer that [Lyn Studio](studio.md) answers to, with commas between |
| `LYN_MAX_SECONDS` | how long one call of the app may take; 60. See [limits](limits.md#the-server) |
| `LYN_JOBS` | `off`: this server does no jobs |
| `MAIL_DRIVER`, `MAIL_FROM`, `SMTP_HOST`, `SMTP_PORT` | for [mail](mail.md) |
| `CACHE_DRIVER`, `REDIS_HOST`, `REDIS_PORT` | for the [cache](cache.md) |
| `LYN_ROC` | where `roc` is, if it isn't in the `PATH` |
