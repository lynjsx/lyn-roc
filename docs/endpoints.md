# Server functions and addresses

## Functions for the page: @Rpc

```roc
# ui/pages/items.lynroc
# @Rpc
# @Public
# @RateLimit(20, 60)
add_item! : Str, I64 => Val
add_item! = |name, count| {
    if name.trim().is_empty() or name.count_utf8_bytes() > 100 { return Lyn.throw!(422, "The name has 1 to 100 characters.") }
    if count < 1 { return Lyn.throw!(422, "At least one, please.") }
    id = Db.insert!("INSERT INTO items (name, count) VALUES (?, ?)", [Lyn.str(name.trim()), Lyn.int(count)])
    Lyn.obj([("id", Lyn.int(id)), ("name", Lyn.str(name.trim())), ("count", Lyn.int(count))])
}

# @Page("/")
Items! : Val => Html
Items! = |_props| {
    items = State.use!("items", Db.query!("SELECT id, name, count FROM items ORDER BY id", []))
    name = State.use!("name", "")
    <main>
        <ul>{items.map(|i| <li key={i.get("id")}>{i.get("count")} x {i.get("name")}</li>)}</ul>
        <form onSubmit={|e| { e.preventDefault(); $items = push(items, add_item!(name, 1)); $name = "" }}>
            <input name="name" value={name} onInput={|e| { $name = e.target.value }} />
            <button>Add</button>
        </form>
    </main>
}
```

```sql
-- database/migrations/001_items.sql
CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT NOT NULL, count INTEGER NOT NULL);
-- down
DROP TABLE items;
```

- A handler calls the function like one of its own, and waits for the answer.
- One of these lines must stand above it, or it isn't compiled: `# @Public` for everybody, `# @Auth` for those who are signed in, `# @Auth("staff")` for a role, `# @Permission("items.add")` for a permission.
- `# @RateLimit(20, 60)`: 20 calls in 60 seconds from one address, then 429.
- What the browser sends must have the types of the function: a text for an `I64`, a fraction, a missing or an extra argument is a 422 before your code runs. With `Val` you check it yourself.
- `Lyn.invalid!([("email", "This isn't an address"), ("name", "Say who you are")])` ends the function with 422 and says what is wrong with each field. [Lyn Admin](admin.md) shows each text beside its field.
- `Lyn.throw!(422, "text")` ends the function. The text of a status below 500 is for the visitor; that of 500 and above goes to the log only, as does a `crash`.
- A page may only call its own functions and those of its app that have `# @Rpc`. All of them can be called by anybody who knows how to write a request, so checks belong into the function, not into the page.

## Addresses for others: @Route

```roc
# ui/Api.lynroc
# @Route("GET", "/api/items/{id}")
one_item! : {} => Val
one_item! = |{}| {
    item = Db.one!("SELECT id, name, count FROM items WHERE id = ?", [Lyn.str(Http.param!("id"))])
    if item.is_null() { return Lyn.throw!(404, "There is no such item") }
    item
}

# @Route("POST", "/api/items")
# @Auth
post_item! : {} => Val
post_item! = |{}| {
    body = Http.body!({})
    id = Db.insert!("INSERT INTO items (name, count) VALUES (?, 1)", [Lyn.str(Lyn.get_str(body, "name", "nameless"))])
    Http.set_status!(201)
    Lyn.obj([("id", Lyn.int(id))])
}

# @Route("GET", "/items.csv")
items_csv! : {} => Val
items_csv! = |{}| Http.csv!("items.csv", Db.query!("SELECT * FROM items", []))

# @Route("GET", "/feed.xml")
feed! : {} => Val
feed! = |{}| Http.respond!(200, "application/xml", "<rss version=\"2.0\"></rss>")
```

What the function gives is sent as JSON. **A route without a guard is open to all**; `lynroc list` shows who may use what. A `GET` must not change anything.

| | |
|---|---|
| `Http.param!("id")`, `Http.query!("q")` | from the address |
| `Http.body!({})` | the form or the JSON |
| `Http.files!({})` | [uploads](uploads-and-storage.md) |
| `Http.header!("X-Name")`, `Http.get_cookie!("name")` | from the headers; "" if it isn't there |
| `Http.req!({})` | all of it: `method path query params headers cookies body files ip` |
| `Http.set_status!(201)`, `Http.set_header!("X-Name", "value")` | for the answer |
| `Http.redirect!("/")`, `Http.respond!(status, type, text)`, `Http.csv!(name, rows)` | end the request |

Requests of other sites' pages are refused for everything but `GET`: a program that isn't a browser can call `/api/items`, a page of another site can't. There are no settings to open an address for other sites (CORS).
