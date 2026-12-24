# In the browser

Handlers, and markup that follows state, run in the browser as JavaScript that `lynroc` makes from your Roc. The rest stays on the server. `lynroc compile file.lynroc` shows both.

Not all of Roc is there in the browser. What isn't is an error of `lynroc check`, never a silent difference.

```roc
# ui/pages/index.lynroc
# @Page("/")
Index! : Val => Html
Index! = |_props| {
    prices = [350, 120, 700]
    names = State.use!("names", ["Ada", "Grace"])
    at_name = State.use!("at_name", 0)
    sum = State.use!("sum", 0)
    name = names.at(at_name)

    <main>
        <p id="a">{"${name.to_str().trim()} has ${name.len().to_str()} letters"}</p>
        <p id="b">{Lyn.thousands(sum.to_i64(0))} {if sum > 1000 { "a lot" } else { "little" }}</p>
        <p id="c">{Str.join_with(names.map(|n| n.with_ascii_uppercased()), ", ")}</p>
        <button onClick={|| {
            $at_name = if at_name == 0 { 1 } else { 0 }
            for p in prices { $sum = sum + p }
            label = if sum > 1000 { "much" } else { "less" }
            console.log(label)
        }}>next</button>
    </main>
}
```

## In markup and in handlers

- `if`, `match`, `and`, `or`, `!`, `==`, `<`, `+`, `-`, `*`, `/`, `//`, `%`, texts with `${...}`, records, lists, tags, `|x| ...`
- on values: `is_null truthy to_str to_i64 to_f64 to_bool abs negate get at has_key set items entries len is_empty first last append concat map map_with_index keep_if drop_if count_if sort_by any all contains starts_with ends_with trim with_ascii_lowercased with_ascii_uppercased to_json`
- of `Lyn`: `null_val str int num bool arr obj from is_null truthy as_str as_int as_num as_bool get get_str get_int get_num get_bool has_key items entries len at set merge push coalesce sort_by to_json classes format_money thousands`
- of `Str`: `join_with trim concat is_empty contains starts_with ends_with with_ascii_lowercased with_ascii_uppercased`

These give the same result on both sides; `tests/test_same.mjs` compares them.

`set` is for maps and `append` (`push`) for lists. On null they begin a new one; on anything else they are an error, so that nothing is lost.

## Only in handlers

- `$name = value` for state, `for x in list { ... }`, `return`
- functions of the server with `# @Rpc`, called as on the server: `$answer = save!(draft)`
- short names: `trim str int num push len at get set contains is_null truthy items to_json remove_at without`
- `navigate(address)`, `navigate(address, { reload: True })`, `reload()`, `confirm(text)`, `alert(text)`, `prompt(text, first)`, `after(milliseconds, || ...)`
- the browser's own: `window document localStorage sessionStorage console location history navigator Math JSON Date FormData URLSearchParams fetch setTimeout clearTimeout` and a few more, and the event: `e.target.value`, `e.key`, `e.preventDefault()`

A function that you wrote at the left edge of a file can be used in the server's part. In the browser's part it can't: put it inside the component, or call it on the server with `# @Rpc`.
