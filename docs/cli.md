# Commands and settings

## lynroc

| | |
|---|---|
| `lynroc new <dir> [--ext=lynroc\|lroc]` | a new project, see [its folders](project-structure.md) |
| `lynroc serve [dir] [--port N] [--host A]` | the server. While developing it follows your changes |
| `lynroc check [dir]` | compiles everything and names every mistake with its file and line |
| `lynroc build [dir] [--out DIR]` | a folder that runs without Roc, see [below](#a-built-app) |
| `lynroc list [dir] [--json]` | pages, routes and functions, and who may use them |
| `lynroc compile <file.lynroc>` | the Roc and the JavaScript that are made from a file |
| `lynroc migrate [dir] [--back]` | runs the [migrations](database.md) that haven't run; `--back` undoes the last ones |
| `lynroc queue:work [dir] [--once]` | does the [jobs](queue-and-schedule.md) |
| `lynroc queue:stats [dir]` | counts them |
| `lynroc schedule:list [dir]` | the functions with `# @Schedule` |
| `lynroc ui:list`, `lynroc ui:add <Name> [dir]` | [ready-made components](ui-components.md) |
| `lynroc clear [dir]` | delete what was compiled: `.lyn-cache`, or what Lyn made in [another cache folder](project-structure.md#lynjson); never a file of the app |
| `lynroc lsp` | the language server for [editors](editors.md) |
| `lynroc version`, `lynroc help` | |

## A built app

`lynroc build my-app` makes `my-app/build/` with a program `app` and what it needs. It runs on computers with the same system and processor, without Roc and without Lyn; SQLite must be there.

```bash
cd build
APP_ENV=production APP_KEY="$(openssl rand -hex 32)" ./app migrate
APP_ENV=production APP_KEY="..." ./app --port 8080
```

Keep the key: another one ends all sessions. `.env` isn't copied into the folder. The program also knows `queue:work`.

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
| `APP_ENV` or `LYN_ENV` | `production` on a live site, `development` on yours. Any other word is taken for `production`, with one warning |
| `APP_KEY` | the key for signing; 32 characters or more. Needed in production; while developing one is made up |
| `TRUSTED_PROXIES` | addresses of the web servers in front of the app, with commas between, see [security](security.md#behind-a-web-server) |
| `LYN_ADMIN_PASSWORD`, `LYN_ADMIN_PASSWORD_HASH`, `LYN_ADMIN_EMAIL`, `LYN_ADMIN_USER`, `LYN_ADMIN_TOKEN`, `LYN_ADMIN_HOSTS` | for [Lyn Admin](admin.md) |
| `LYN_STUDIO_HOSTS` | other names of this computer that [Lyn Studio](studio.md) answers to, with commas between |
| `LYN_MAX_SECONDS` | how long one call of the app may take; 60. See [limits](limits.md#the-server) |
| `LYN_JOBS` | `off`: this server does no jobs |
| `MAIL_DRIVER`, `MAIL_FROM`, `SMTP_HOST`, `SMTP_PORT` | for [mail](mail.md) |
| `CACHE_DRIVER`, `REDIS_HOST`, `REDIS_PORT` | for the [cache](cache.md) |
| `LYN_ROC` | where `roc` is, if it isn't in the `PATH` |
