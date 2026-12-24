# Context

A context is state that several components of a page share, such as a theme or the number of things in a cart.

```roc
# ui/pages/shop.lynroc
CartBadge! : Val => Html
CartBadge! = |_props| {
    cart = State.context!("cart", "cart", 0)
    <span class="badge">{cart} in the cart</span>
}

AddButton! : Val => Html
AddButton! = |props| {
    cart = State.context!("cart", "cart", 0)
    <button type="button" onClick={|| { $cart = cart + 1 }}>Add {props.get("name")}</button>
}

# @Page("/")
Shop! : Val => Html
Shop! = |_props| {
    <main>
        <CartBadge />
        <AddButton name="Mug" />
        <AddButton name="Teapot" />
    </main>
}
```

`State.context!("cart", "cart", 0)`: the name of the variable, the key that the components share, and the first value. The first component on the page says what the first value is.

With `"navigation": "spa"` a context stays when the visitor goes to another page. It is gone after a reload: what has to last belongs into the [session](auth-and-middleware.md#the-session) or the [database](database.md).
