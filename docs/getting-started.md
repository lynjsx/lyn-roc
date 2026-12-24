# Getting started

Lyn Roc is version 0.1.1 and **incubating: early, not security-reviewed, may change**.

## What you need

git, a C compiler, `make`, SQLite 3 with its header, and [Roc](https://www.roc-lang.org) **0.1.0**, exactly [this release](https://github.com/roc-lang/roc/releases/tag/0.1.0): Roc changes from version to version, and other ones haven't been tried.

```bash
sudo apt install git curl build-essential libsqlite3-dev        # Ubuntu, Debian
xcode-select --install                                          # macOS: it has all of them
```

```bash
# Roc: linux_arm64, linux_x86_64, macos_apple_silicon or macos_x86_64
roc=roc-linux_x86_64-0.1.0
curl -fLO "https://github.com/roc-lang/roc/releases/download/0.1.0/$roc.tar.gz"
mkdir -p roc-0.1.0 && tar xzf "$roc.tar.gz" -C roc-0.1.0 --strip-components=1
export PATH="$PWD/roc-0.1.0:$PATH"
roc version                                                     # Roc compiler version 0.1.0
```

If `roc` isn't in your `PATH`, put its place into `LYN_ROC`.

## The first app

```bash
git clone https://github.com/lynjsx/lyn-roc
make -C lyn-roc
export PATH="$PWD/lyn-roc/bin:$PATH"
lynroc new my-app
cd my-app
lynroc migrate
lynroc serve
```

Open http://127.0.0.1:8080, and sign up at http://127.0.0.1:8080/register. [Studio](studio.md), the developer's tools, is at http://127.0.0.1:8080/_lyn/studio.

The lines with `export` count in this terminal only: put them into `~/.profile` (`~/.zprofile` on macOS) with the whole paths, or link `lyn-roc/bin/lynroc` into a folder of your `PATH`. Make apps beside `lyn-roc`, not in it: git would take them for a part of Lyn.

| | |
|---|---|
| `lynroc new my-app` | a page, sign-up, sign-in and a dashboard |
| `lynroc new my-app --saas` | the same with projects and settings, each account its own |
| `lynroc new my-app --minimal` | one page |
| `lynroc new my-app --api` | addresses that answer with JSON, no pages |

The first start takes some seconds, because Roc compiles the platform too. After that a change is on the page at once, or a second or two later if Roc has to compile.

## A page

Put this into `ui/pages/index.lynroc`, in place of what is there:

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
| `ui/pages/*.lynroc` | pages and layouts: `login`, `register` and `dashboard` are for [signing in](auth-and-middleware.md), `notfound` is the page for a wrong address |
| `ui/account.lynroc` | the functions of the server that they call |
| `ui/**/*.lynroc` | everything else: components, server functions |
| `public/` | files that everybody can open |
| `database/migrations/*.sql` | the tables of the database |
| `lyn.json` | settings, see [lyn.json](cli.md#lynjson) |
| `.env` | secrets; it isn't in git |
| `storage/` | uploaded files |
| `.lyn-cache/` | what `lynroc` builds, the cache, and mails while developing; it can be deleted |

Then: [pages](pages.md), [components](components.md), [server functions](endpoints.md), [database](database.md), [signing in](auth-and-middleware.md). `lynroc check` compiles everything and names every mistake with its line. `lynroc make:crud Product name:string price:float` makes a page for a table: [make:crud](cli.md#makecrud).
