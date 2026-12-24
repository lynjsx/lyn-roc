# Lyn Roc (incubating: early, not security-reviewed, may change)

Web pages with state, written in [Roc](https://www.roc-lang.org): markup in a Roc function, handlers beside it, and functions of the server that the page calls like any other.

**[Lyn Roc on lynjsx.com](https://lynjsx.com/roc)** · [Guides](https://lynjsx.com/roc/docs) · [Live demos](https://lynjsx.com/roc/demo)

Version 0.1.1. It is the Roc port of [Lyn](https://lynjsx.com). What isn't there yet is in [docs/limits.md](docs/limits.md).

```roc
# ui/pages/index.lynroc
# @Page("/")
Index! : Val => Html
Index! = |_props| {
    Lyn.page_title!("Tickets")
    quantity = State.use!("quantity", 2)
    answer = State.use!("answer", "")

    <main>
        <button disabled={quantity == 0} onClick={|| { $quantity = quantity - 1 }}>less</button>
        <b>{quantity}</b>
        <button onClick={|| { $quantity = quantity + 1 }}>more</button>
        <p>Total: {quantity * 25}</p>
        <button onClick={|| { $answer = order_tickets!(quantity) }}>Order</button>
        <p>{answer}</p>
    </main>
}

# @Rpc
# @Public
order_tickets! : I64 => Str
order_tickets! = |quantity| {
    if quantity < 1 or quantity > 20 { return "Order between 1 and 20 tickets." }
    "Ordered: ${quantity.to_str()} tickets"
}
```

- The page is made on the server. The browser gets JavaScript only for the parts that change.
- `State.use!` makes a value that the page follows. Nothing else does.
- A function for the browser says who may call it, or it isn't compiled.
- Pages, layouts, shared state, sessions and permissions, SQLite with migrations, jobs, uploads, mail; Lyn Studio while developing and Lyn Admin for those who run the app.

## Start

You need [Roc 0.1.0](https://github.com/roc-lang/roc/releases/tag/0.1.0), exactly this version, a C compiler, `make` and SQLite. It is tested on macOS with Apple silicon and on Linux (x86-64).

```bash
make
./bin/lynroc new my-app
./bin/lynroc serve my-app     # http://127.0.0.1:8080
./bin/lynroc check my-app
./bin/lynroc build my-app     # a program that runs without Roc, in my-app/build/
```

Then read [Getting started](docs/getting-started.md), or all [guides](docs/README.md).

## Examples

| `examples/` | |
|---|---|
| `showcase` | one page with the basics |
| `site` | a small shop with a cart |
| `board` | a board without accounts, the same for all |
| `kanban` | projects, lists, dragging, labels, files, a plan with sprints, insights, a CSV |
| `roster` | shifts of a café, leave, swaps, free shifts, wages and budgets that only the manager sees |
| `coop` | savings, shares, loans with co-makers, votes, a shop, raffles, petty cash; nobody decides about oneself |
| `forum` | threads in Markdown, tags, polls, votes, messages, reports, a moderator |

The last four have accounts and a database:

```bash
cp examples/kanban/.env.example examples/kanban/.env    # choose the password in it
./bin/lynroc migrate examples/kanban
./bin/lynroc serve examples/kanban
```

They are there to read and to test with, not to run a business.

## Working on Lyn Roc

```bash
npm ci                # jsdom, for the tests
make test
make SAN=1 test       # with the address and undefined-behaviour sanitizers
make coverage         # which lines of src/ the tests reach
make check-demos
```

| | |
|---|---|
| `platform/` | the platform, in Roc: values, markup, state, and what an app can ask of the server |
| `src/lyn_compiler.c`, `src/lyn_component.c` | from `.lynroc` to Roc and JavaScript, in C |
| `src/lyn_roc.c`, `src/lyn_bridge.c` | between the server and the compiled app |
| `src/` | the server, sessions, SQLite, jobs, Studio, Admin, the `lynroc` command, in C |
| `runtime/` | the browser's part, ready-made components, the start of a new project |

`runtime/dist/roc.js` is this port's own. The other files there are the same in all ports of Lyn: change them in lyn-php. What was hard, and why things are as they are: [PORTING_NOTES.md](PORTING_NOTES.md).

Report security problems privately: [SECURITY.md](SECURITY.md). Licence: MIT.
