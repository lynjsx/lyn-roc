# Pages

A page is a function from `Val` to `Html` with `# @Page("...")` above it. The name begins with a capital and ends with `!`.

```roc
# ui/pages/shop.lynroc
products : List({ sku : Str, name : Str, cents : I64 })
products = [{ sku: "mug", name: "Mug", cents: 1200 }, { sku: "pot", name: "Teapot", cents: 3400 }]

# @Page("/")
Shop! : Val => Html
Shop! = |props| {
    Lyn.page_title!("Shop")
    Lyn.page_meta!("description", "Tea things")
    word = Lyn.get_str(props, "q", "")
    found = products.keep_if(|p| p.name.contains(word))
    <section>
        <h1>Shop</h1>
        <ul>{found.map(|p| <li><a href={"/products/${p.sku}"}>{p.name}</a></li>)}</ul>
    </section>
}

# @Page("/products/{sku}")
Product! : Val => Html
Product! = |props| {
    match products.find_first(|p| p.sku == Lyn.get_str(props, "sku", "")) {
        Err(_) => Lyn.throw!(404, "There is no such product")
        Ok(p) => {
            Lyn.page_title!(p.name)
            <section><h1>{p.name}</h1><p>{Lyn.format_money(p.cents)}</p></section>
        }
    }
}

# @Page("/old-shop")
OldShop! : Val => Html
OldShop! = |_props| Http.redirect!("/")
```

- `{sku}` is a part of the address. A page gets those parts and what stands behind the `?` as its `props`; a part of the address wins over a value of the same name. `Http.param!("sku")` and `Http.query!("q")` give one of them as text.
- `Lyn.throw!(404, "...")` ends the page with this status and text. `Http.set_status!(404)` changes the status and goes on.
- `Http.redirect!` goes to another page of the same site only. `Http.redirect_away!` goes to another site; never give it an address from a visitor.
- A page or route with just the address comes first, then a file in `public/`, then a page with a `{part}`.

## Layouts

`# @Layout` marks what all pages have around them. The page is in `children`.

```roc
# ui/pages/layout.lynroc
# @Layout
Layout! : Val => Html
Layout! = |props| {
    Lyn.page_stylesheet!("/shop.css")
    <div class="site">
        <nav><a href="/">Shop</a></nav>
        <main>{props.get("children")}</main>
    </div>
}

# @NotFound
NotFound! : Val => Html
NotFound! = |_props| <h1>There is no such page</h1>

# @Page("/print")
# @NoLayout
Print! : Val => Html
Print! = |_props| <pre>Only this</pre>
```

`# @NotFound` is the page for addresses that lead nowhere.

## From page to page

With `"navigation": "spa"` in `lyn.json` a click on a link of the site loads the next page into the present one: the layout stays, with its state, and so do [contexts](context.md). Without it a click loads a new page, and a page without state has no JavaScript at all.

In a handler, `navigate("/")` goes to another page and `reload()` loads this one again. After signing in or out use `reload()` or `navigate("/", { reload: True })`, so that nothing of the other account stays.
