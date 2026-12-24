# Limits

Lyn Roc is version 0.2.0 and **incubating: early, not security-reviewed, may change**. It is tested, but nobody has built on it yet. This page says what isn't there, and what behaves in a way you might not expect.

It was made with **Roc 0.1.0** (the release of 2026-11-30, `roc version` says `Roc compiler version 0.1.0`). Roc still changes. Another version may not compile `platform/`, and an app must be built with the version that Lyn Roc was tried with.

It is built and tested on macOS with Apple silicon and on Linux (Ubuntu 24.04, x86-64). A new app was made, run and built on Linux on ARM too; the tests haven't run there.

## Not there

- **Signing in with other services** (OAuth, OpenID, SAML), a second factor, mails to confirm an address or reset a password
- **Requests to other servers**: there is no HTTP client in the platform. A handler in the browser can use `fetch`
- **Services** that call each other, a gateway
- **Databases** other than SQLite; a builder for queries, models
- **Storage** on other computers (S3); work on pictures
- **Mail** with an encrypted connection, a sign-in at the mail server, HTML or attachments
- **Middleware** of your own, settings for CORS
- **Checks of input by rules** (`required|email`): write them in Roc, and answer with `Lyn.invalid!`, see [Server functions](endpoints.md)
- **Some of what the examples of the other languages do**: no public holidays in the roster, no pictures of people, reactions or levels of trust in the forum. Nobody can become somebody else without a password in any of them; the other languages have a button for that while developing
- **A library for tests** of an app, formatting of `.lynroc` files, going to a definition in the editor
- **Translations**, other formats for numbers and dates
- **Windows**

## The server

| | |
|---|---|
| Address of a request | 8 KB |
| Headers | 32 KB, 100 of them |
| Body | 1 MB, JSON at most 64 levels deep; with files 50 MB, in memory |
| Connections at the same time | 256, of these 128 for live values |
| Time for one call of the app | 60 s (`LYN_MAX_SECONDS`) |
| Memory for one call of the app | 512 MB |
| Calls of functions in one request | 100 |
| Sessions | 12 hours without a visit, 7 days at most |

- **One call of the app runs at a time.** Requests are read and answered side by side, but your Roc code and its questions to the database wait for each other. A slow function makes everybody wait: put the work into a [job](queue-and-schedule.md) and run `queue:work` apart.
- A call that takes longer than `LYN_MAX_SECONDS`, or a recursion without an end, ends the process that serves the app, and the server starts another one:
  - After a page or a function that did it, at once, however often that happens. Who asked for it gets status 500. Visitors whose turn hadn't come get 503 with `Retry-After`; those who arrive in between wait a moment.
  - After a job or a scheduled function that did it, at once too, but that process runs jobs and scheduled functions only after 1 second, then 2, 4 and so on, up to 30. A function that was due in this minute doesn't run again in it.
  - When the process ends before it can answer anybody (`# @Init` goes wrong, say), after 1 second, 2, 4 and so on, up to 30. Visitors meanwhile get 503 with `Retry-After`. In development a changed file ends the wait. An app that never started isn't tried without end: the server says why and ends.
  - A connection can still be cut off without an answer: when the system ends the process (`kill -9`, no memory left), or while an answer or a live connection was on its way.
- HTTP/1.1. No TLS, no HTTP/2, no compression: that is the work of the web server in front of it.
- Limits, the cache in memory and live channels belong to one process.
- A tunnel such as `ssh -R` can make a visitor look like one at this computer: see [Lyn Studio](studio.md#who-can-open-it).

## The language

- What can stand in handlers, and in markup that follows state, is [a part of Roc](browser-stdlib.md). A function at the left edge of a file can't be used there, also not one that draws: `{names.map(|n| badge(n))}` works when `names` doesn't change in the browser, and otherwise is an error.
- A condition about state can't choose between two `return`s with markup. Put it into the markup: `<main>{if open { ... } else { ... }}</main>`.
- Props don't follow state: a component that gets `{count}` as a prop is an error if `count` is state. Use a [context](context.md).
- State stands in front of the markup, on lines of its own, and not in a condition.
- `State` and fields of a `Val` need `.truthy()` where Roc wants a `Bool`, and `.to_str()` in `"${...}"`.
- `if` needs an `else` when it gives a value: `{if a { <b>x</b> } else { "" }}`.
- Numbers without a type are decimal numbers in Roc. For a parameter of the type `I64` write the type above the function.
- Fields of a record come in the order of the alphabet when it becomes a map. `Lyn.obj` keeps the order in which they are written.
- Two files can't use each other: Roc has no circles between modules. Lyn names the files.
- Whole numbers above 9,007,199,254,740,991 lose digits in the browser.
- The first compile of an app takes several seconds, each change one or two.

## What was measured

`make coverage` measures the server's code in C, with clang: the tests reach 93 % of its lines, and 94 % of those of Studio, Admin and the language server; fewer is an error. For Roc and for `runtime/dist/roc.js` there is no figure. `tests/test_same.mjs` compares what the server and the browser make of 262 expressions.
