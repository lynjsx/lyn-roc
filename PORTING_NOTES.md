# Porting notes

What Lyn Roc is made of, and what Roc 0.1.0 asked for. For those who work on it, or port it to the next version of Roc.

## What is Roc, what is C

Roc leaves sockets, files, threads and SQLite to its *platform*. A platform has a part in Roc, which apps see, and a part in another language, the *host*.

| | |
|---|---|
| Roc: `platform/*.roc` | `Val` (the values), `Html`, `Lx` (marks in markup), `State`, and the modules that ask the server: `Db`, `Auth`, `Http`, `Storage`, `Queue`, `Mail`, `Cache`, `Live`, `LynCrypto`, `Env`, `Lyn` |
| Roc: the app | what `lynroc` writes for each `.lynroc` file into `.lyn-cache/`, and `main.roc` with a `match` over all names |
| C: `src/` | the server, sessions, SQLite, jobs, mail, Studio, Admin, the compiler and the language server. It comes from lyn-c, whose rules and tests for security it shares |
| JavaScript: `runtime/dist` | the browser's part. `roc.js` does in the browser what `Val.roc` and `Lyn.roc` do on the server |

The app is compiled into a shared library, together with `src/lyn_bridge.c`. The server loads it with `dlopen` in a process of its own; when a file changes, a new process loads a new library.

## Decisions

- **One function between the two.** Everything goes through `roc_dispatch` (server to app) and `Host.call!` (app to server), as texts: a name and JSON. Roc's layout of records and tags in memory may change with every version, this doesn't. It costs a little time in each call.
- **`Val` is a type with tags in Roc**, not a text with JSON. A text that looks like a number or like JSON stays a text.
- **Expressions in markup are Roc, word for word.** Lyn doesn't guess types: Roc checks them, and its errors are led back to the line of the `.lynroc` file with marks (`#L12`) in what is written for it.
- **Only a part of Roc is there in the browser**, from fixed lists in `src/lyn_component.c`. What isn't in them is an error of the compiler. `tests/test_same.mjs` compares both sides.
- **State has a name as its first argument** (`State.use!("count", 0)`), because a function of Roc can't know the name of the variable it is for. The compiler checks that they are the same.
- **`$count = ...` sets state.** Roc has `$` for variables that change; in a handler the same sign says the same.
- **A condition is asked twice when state is in it.** In `if admin and n > 0 { ... }` the browser decides, but `may_be` in `src/lyn_component.c` writes a second question for the server: can this be true at all? If not, the values behind it aren't sent. `tests/test_secrets.mjs` has the forms that such a condition can take; add yours there before you change it.
- **The server is C, not Roc**, because one tested server for lyn-c and Lyn Roc is better than two.

## Roc 0.1.0

- Functions can't begin with a capital: the component `Card!` is `c_Card!` in the Roc that is written.
- Modules can't use each other in a circle, and the compiler's message has no place in it. Lyn looks for it first and names the files.
- `roc build` ends with 2 when it has only warnings. Lyn looks for errors in what it says.
- `crash` and a failed `expect` call the host. It leaves the call with `longjmp`, and gives back all memory that the app took in it: Roc itself can't clean up at that point. That is why every piece of memory is noted in `src/lyn_roc.c`.
- The app runs under one lock. Roc's code has no threads, and the memory of a call is counted in one place.
- A path to the platform must be relative: it is written beside the app, into `.lyn-cache/`.
- Sorting wants `[Before, Same, After]`, and numbers without a type are `Dec`. `Lyn.sort_by` and `Val` are there so that apps don't meet this often.
- Roc links `targets/<machine>/bridge.o` into the library. `lynroc` carries this small file and the platform inside itself, so nobody who writes an app needs a C compiler.

## For the next version of Roc

1. `make test`. `test_same.mjs` and `test_core.mjs` say first what has changed.
2. Look at `src/lyn_bridge.c`: it holds the few symbols that a compiled app and its host share.
3. Look at how `src/lyn_compiler.c` reads errors (`── title ── file:line:column`).
4. Change the version and the checksums in `.github/workflows/tests.yml`, in `docs/limits.md`, `docs/getting-started.md`, `README.md` and `llms.txt`.
