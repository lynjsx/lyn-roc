# Security

Lyn Roc is **incubating: early, not security-reviewed, may change**. It follows the rules that all ports of Lyn share, and each has a test here, but nobody from outside has looked at it. Don't put it where a mistake would be expensive.

Report a problem privately: see `SECURITY.md`.

## Before the app is on the internet

1. `lynroc build`, and run that: no Roc and no sources on the server.
2. `APP_ENV=production`, and an `APP_KEY` from `openssl rand -hex 32`. The app doesn't start with a missing or short key.
3. TLS, from a web server in front of the app, and `TRUSTED_PROXIES` for its address.
4. `LYN_ADMIN_PASSWORD`, if somebody should use [Lyn Admin](admin.md) with a password: a long one.
5. `lynroc list`: who may use which page, route and function? A page or route without a guard is open to all.
6. A user of its own for the server. The database and `storage/` can be read by that user only.

### Behind a web server

The app listens on `127.0.0.1` and speaks plain HTTP. The web server has to tell it who asks for what:

```nginx
location / {
  proxy_pass http://127.0.0.1:8080;
  proxy_set_header Host $host;
  proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
  proxy_set_header X-Forwarded-Proto $scheme;
}
```

With `TRUSTED_PROXIES=127.0.0.1` the app believes these headers, and only from there: cookies become `Secure`, limits count for the visitor and not for the proxy. Without it everybody is `127.0.0.1` for the limits.

## What Lyn does, and what is yours

- **Text on a page** is escaped, and addresses in attributes are checked. Yours: `Html.raw` and `Http.respond!` take what you give them.
- **Every function for the browser** says who may call it. Yours: whether *this* order is one of *this* customer. Ask the database for `id` and `user_id` together.
- **Arguments** have the type that you declared. Yours: what is inside a `Val`, how long a text is, and whether a number makes sense.
- **SQL values** are sent apart from the statement. Yours: never put a value into the text of a statement.
- **A page of another site** can't make a visitor's browser change something here. Yours: a `GET` must not change anything.
- **What a page gets** can be read by its visitor: all of a state, contexts, and the values that handlers use, shown or not. What stands behind a condition that the server can decide isn't sent when the answer is no: with `if admin and n > 0 { <b>{secret}</b> } else { "" }` a guest gets nothing of `secret`. Yours: the value of a state. Write `State.use!("rows", if admin { all_rows } else { Lyn.arr([]) })`, or leave the fields out of the query.
- **Scripts of others**: the header `Content-Security-Policy` forbids frames, plugins and another `<base>`, and says nothing about scripts. Yours, if you want more: `Http.set_header!("Content-Security-Policy", ...)`.

## The rules, and their tests

The numbers are those of the list that all ports of Lyn share. The tests are in `tests/`: `core` is `test_core.mjs`, and so on; `units` are the tests in C.

| Rule | What is done here | Tests |
|---|---|---|
| H-01 Tools for developing | Studio, hot reload and the quick sign-in only while developing and for a visitor at this computer, asked in one function (`lyn_http_dev_allowed`); the quick sign-in not with an admin password | `visitor`, `security`, `units` |
| H-02 Details of errors | the text of a crash, of SQL or of a status of 500 and more goes to the log; a visitor reads a general sentence | `security`, `core` |
| H-03 Key for signing | no start in production without a good one | `security`, `cli` |
| H-04 Version | not in headers or `/_lyn/health` | `security` |
| H-05 Headers | `nosniff`, no frames, `base-uri` and `object-src`, HSTS in production. No rule about scripts | `security` |
| H-06 Sizes | request line 8 KB, headers 32 KB and 100, body 1 MB, uploads 50 MB, JSON 64 deep, 100 calls in one request, time limits; requests that could be read in two ways are refused | `security`, `drivers`, `load`, `units` |
| H-07 Other sites | `Origin`, `Sec-Fetch-Site`, JSON and a header of its own for functions; no token | `security`, `visitor` |
| H-08 Lines in headers | refused in names and values | `security`, `server` |
| H-09 Redirects | only within the site, also with tabs, backslashes and `http:/`; `redirect_away!` for others | `security`, `server` |
| H-10 Files | only below `public/` and `storage/`, none with a dot, no links that lead out | `security`, `server` |
| H-11 Sessions | random, kept as a hash, `HttpOnly`, `SameSite=Lax`, new after signing in, ended on the server; 12 hours idle, 7 days at most | `security` |
| H-12, H-37 Address of the visitor | from a header only if the proxy is trusted | `visitor`, `security` |
| H-13 Guards | a function without one isn't compiled; a guard nobody would ask is an error; the same in a batch; a right that the code gives no more is gone | `core`, `security`, `drivers` |
| H-14, H-47 Limits | per visitor and function; the admin password also in all | `security`, `load` |
| H-15 Passwords | PBKDF2-SHA-256 with 600,000 rounds; as slow without an account | `server`, `units` |
| H-16 Secrets | from the system's random numbers, compared in constant time | `server`, `units` |
| H-17 Signed texts | with an end; JWT only HS256 | `server` |
| H-19 Live channels | nobody listens without a rule; asked for each channel | `security` |
| H-22 SQL | values apart; one statement; the number of values must be right | `server`, `security` |
| H-23, H-24 Checks of input | types and ranges, no argument too many | `core`, `security` |
| H-25 Addresses in attributes | known schemes only, on the server and in the browser; no values in `<script>`; nobody can send markup as markup | `same`, `core`, `security` |
| H-26 Keys such as `__proto__` | only keys | `core` |
| H-27 JSON in a page | can't end its script; bytes that are no text are no error | `security`, `units` |
| H-28 Mail | one line per header, a line with a dot ends nothing | `server` |
| H-29 Uploads | kind by content; HTML and SVG aren't kept; stored files with a CSP that runs nothing | `security` |
| H-30 Stored files | only for their owner (0600, 0700); sessions and secrets not in Studio | `server`, `security`, `cli` |
| H-32 to H-35, H-52 The project | `SECURITY.md`, updates proposed, `.gitignore`, no packages at run time, workflow with fixed actions and a fixed Roc | `security` |
| H-36 Long input | nothing that takes ever longer | `security`, `units` |
| H-39 Spellings of an address | decoded once, before anything looks at it; pages of accounts in no cache | `security` |
| H-40 Log and jobs | a line of the log stays a line; a job's error isn't told to the browser | `server`, `security` |
| H-44 CSV | no formulas | `security` |
| H-45, H-46 Admin and Studio | permissions hold there too; passwords and tokens are never shown; SQL only reads | `security`, `tools` |
| H-50 Temporary files | only in the app's folder or in one of its own, for their owner | `lsp`, `cli` |
| H-53 End of sessions | a new password, a role taken away, an account deleted | `security`, `server` |

A number that isn't in the table is about something that Lyn Roc doesn't have: requests to other servers (H-31), signing in with other services (H-20), services between apps (H-18, H-42), checks by lists of rules (H-21). H-48 is about the browser's part, which is the same as in lyn-php and tested there.

## Roc and C

The server is written in C, the app in Roc. A `crash`, a failed `expect`, a sum that doesn't fit or a division by zero in Roc ends one request with a 500; the server goes on. The C part is tested with the address and undefined-behaviour sanitizers (`make SAN=1 test`), also with 40 visitors at once and with broken input..
