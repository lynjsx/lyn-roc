# Getting started

Lyn Roc is version 0.1.0 and **incubating: early, not security-reviewed, may change**.

## What you need

- [Roc](https://www.roc-lang.org) **0.1.0**, the release of 2026-11-30. Roc changes from version to version; other ones haven't been tried. If `roc` isn't in your `PATH`, put its place into `LYN_ROC`.
- A C compiler, `make` and the headers of SQLite, to build the `lynroc` command once. macOS has them with the command line tools; Ubuntu with `apt install build-essential libsqlite3-dev`.

```bash
make
./bin/lynroc new my-app
./bin/lynroc serve my-app     # http://127.0.0.1:8080
```

The first start takes some seconds, because Roc compiles the platform too. After that a change is on the page at once, or a second or two later if Roc has to compile.

## A page

```roc
# ui/pages/index.lynroc
# @Rpc
# @Public
order_tickets! : I64 => Str
order_tickets! = |quantity| {
    if quantity < 1 or quantity > 20 { return "Order between 1 and 20 tickets." }
    "Ordered: ${quantity.to_str()} tickets"
}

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
```

What happens here:

- `Index!` runs on the server and makes the whole page. The browser gets JavaScript for the parts that change, and only for them.
- `State.use!` makes a value that the page follows. Nothing else does.
- `$quantity = ...` in a handler gives it a new value.
- `order_tickets!` runs on the server. `# @Rpc` says that the page may call it, `# @Public` that everybody may. Without a line that says who, it isn't compiled.

## Where things are

| | |
|---|---|
| `ui/pages/*.lynroc` | pages and layouts |
| `ui/**/*.lynroc` | everything else: components, server functions |
| `public/` | files that everybody can open |
| `database/migrations/*.sql` | the tables of the database |
| `lyn.json` | settings, see [lyn.json](cli.md#lynjson) |
| `.env` | secrets; it isn't in git |
| `storage/` | uploaded files |
| `.lyn-cache/` | what `lynroc` builds, the cache, and mails while developing; it can be deleted |

Then: [pages](pages.md), [components](components.md), [server functions](endpoints.md), [database](database.md), [signing in](auth-and-middleware.md). `lynroc check` compiles everything and names every mistake with its line.
