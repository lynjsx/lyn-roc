# Components

A component is a function from `Val` to `Html` whose name begins with a capital and ends with `!`. It is used as a tag.

```roc
# ui/components/Greeting.lynroc
Greeting! : Val => Html
Greeting! = |props| {
    name = Lyn.get_str(props, "name", "World")
    <section class="greeting">
        <h2>Hello, {name}!</h2>
        {props.get("children")}
    </section>
}
```

```roc
# ui/pages/index.lynroc
# @Page("/")
Index! : Val => Html
Index! = |_props| {
    <main>
        <Greeting name="Ada"><p>Welcome back.</p></Greeting>
        <Greeting />
    </main>
}
```

A component or function of another file is found by its name; there is nothing to import for components. Functions are called with the name of their file: `Catalog.find("mug")` for `find` in `ui/Catalog.lynroc`. `# @Module(Name)` at the top of a file gives it another name. An `import Catalog` may stand at the top; `exposing` and `as` can't.

## Markup

| | |
|---|---|
| `{value}` | text, escaped. Only `Html` is put in as it is |
| `{Html.raw(text)}` | markup from a text. Everything in it must be your own |
| `class={if on { "active" } else { "" }}` | a value for an attribute |
| `disabled={count == 0}` | without the attribute when it is `False` |
| `{if a { <b>yes</b> } else { "" }}` | a condition; Roc wants both sides |
| `{items.map(\|x\| <li>{x}</li>)}` | a list |
| `{items.map_with_index(\|x, i\| ...)}` | with the number of the row |
| `<>...</>` | several elements without one around them |

What stands in braces is Roc, checked by Roc, and errors name the line of your file. Addresses such as `javascript:` don't get into `href` and the like. Values can't be put into `<script>` or into the text of an event; both are errors.

## State

```roc
# ui/pages/notes.lynroc
# @Rpc
# @Public
save_note! : Str => Str
save_note! = |text| {
    if text.trim().is_empty() { return Lyn.throw!(422, "A note needs a text.") }
    text.trim()
}

Counter! : Val => Html
Counter! = |props| {
    n = State.use!("n", Lyn.get_int(props, "start", 0))
    twice = n * 2
    <p class="counter">
        <output>{n} x 2 = {twice}</output>
        <button type="button" onClick={|| { $n = n + 1 }}>+</button>
    </p>
}

# @Page("/notes")
Notes! : Val => Html
Notes! = |_props| {
    notes = State.use!("notes", [{ text: "Water the plants", urgent: True }, { text: "Read a book", urgent: False }])
    only_urgent = State.use!("only_urgent", False)
    draft = State.use!("draft", "")
    shown = notes.keep_if(|n| !only_urgent.truthy() or n.get("urgent").truthy())
    add = |urgent| {
        $notes = push(notes, { text: save_note!(draft), urgent: urgent })
        $draft = ""
    }

    <main>
        <Counter start={1} />
        <Counter start={10} />
        <label><input type="checkbox" checked={only_urgent} onChange={|e| { $only_urgent = e.target.checked }} /> only urgent</label>
        <ol>{shown.map(|n| <li class={if n.get("urgent").truthy() { "urgent" } else { "" }}>{n.get("text")}</li>)}</ol>
        <form onSubmit={|e| { e.preventDefault(); add(False) }}>
            <input value={draft} onInput={|e| { $draft = e.target.value }} />
            <button>Add</button>
        </form>
    </main>
}
```

- `State.use!("n", first)` makes a value the page follows. The text must be the name of the variable. Every use of a component has its own state.
- `twice` is worked out of state, so it follows too. Any other variable is worked out once, on the server.
- `$n = ...` in a handler gives state a new value. For anything that isn't state this is an error.
- A list or map isn't changed in place: `$notes = push(notes, x)`.
- State is a [`Val`](#values). Use `.truthy()` where Roc wants a `Bool`, as in `if open.truthy() { ... }`. Comparisons such as `n == 0` give a `Bool` already.
- `add` is a function for handlers. It is indented, inside the component.
- A handler waits for a function of the server by itself. If the server refuses, the handler ends there, and the visitor sees the server's text.
- State stands on lines of its own in front of the markup, not in a condition.
- Props are read once, when the page is made: a prop with a value that changes in the browser is an error. Use a [context](context.md) for that.

Events: `onClick`, `onInput`, `onChange`, `onSubmit`, `onKeyDown`, `onFocus`, `onBlur`, `onDragStart`, `onDrop` and the browser's other ones, on tags of HTML. What can stand in a handler: [In the browser](browser-stdlib.md).

## Values

Props, state, rows of the database and what the browser sends are of the type `Val`: null, a boolean, a number, a text, a list, a map or markup.

| | |
|---|---|
| `v.get("name")`, `v.at(0)` | a field, an item; null if it isn't there |
| `Lyn.get_str(v, "name", "")`, `Lyn.get_int(...)`, `Lyn.get_bool(...)` | a field as a type of Roc |
| `v.to_str()`, `v.to_i64(0)`, `v.to_bool(False)` | the value itself; the argument is for when it can't be read |
| `v.truthy()` | not null, `False`, 0, `""`, `[]` or `{}` |
| `v.map`, `v.keep_if`, `v.sort_by`, `v.len()` | as with a list of Roc |
| `v + 1`, `v < 3` | counts with numbers; with a text on one side `+` puts them together |
| `Val.from({ name: "Ada" })` | from a record, list or tag. The fields come in the order of the alphabet |
| `Lyn.obj([("name", Lyn.str("Ada"))])` | a map in the order that is written |

A map keeps the order of its keys, also in the browser.
