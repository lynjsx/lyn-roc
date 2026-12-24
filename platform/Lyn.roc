import Host
import Val

## Making and reading values, and what a page says about itself.
Lyn := [].{
    ## ---- Making values ----
    null_val : Val
    null_val = Null

    str : Str -> Val
    str = |s| Str(s)

    int : I64 -> Val
    int = |n| Int(n)

    num : F64 -> Val
    num = |f| Num(f)

    bool : Bool -> Val
    bool = |b| Bool(b)

    ## A map; its keys stay in this order. Of a key that is there twice the last one counts.
    obj : List((Str, Val)) -> Val
    obj = |l| {
        var $seen = []
        var $twice = False
        for (k, _) in l {
            if $seen.contains(k) { $twice = True }
            $seen = $seen.append(k)
        }
        if $twice { l.fold(Map([]), |m, (k, v)| Val.set(m, k, v)) } else { Map(l) }
    }

    arr : List(Val) -> Val
    arr = |l| List(l)

    ## Any value of Roc: a record, a list, a tag, a number.
    from : a -> Val where [a.encoder_for : Val.Enc -> (a, Val.ESt -> Try(Val.ESt, []))]
    from = |x| Val.from(x)

    ## ---- Reading values ----
    is_null : Val -> Bool
    is_null = |v| v.is_null()

    ## Is it something? Not null, False, 0, "", [] or {}.
    truthy : Val -> Bool
    truthy = |v| v.truthy()

    ## As text; "" for null.
    as_str : Val -> Str
    as_str = |v| v.to_str()

    ## As a whole number: 12, 12.9 and "12 kg" give 12. What isn't a number gives `other`.
    as_int : Val, I64 -> I64
    as_int = |v, other| v.to_i64(other)

    as_num : Val, F64 -> F64
    as_num = |v, other| v.to_f64(other)

    ## True or False; `other` for null. The texts "false" and "0" are False.
    as_bool : Val, Bool -> Bool
    as_bool = |v, other| v.to_bool(other)

    ## The field of a map, or null.
    get : Val, Str -> Val
    get = |v, key| v.get(key)

    get_str : Val, Str, Str -> Str
    get_str = |v, key, other| {
        x = v.get(key)
        if x.is_null() { other } else { x.to_str() }
    }

    get_int : Val, Str, I64 -> I64
    get_int = |v, key, other| v.get(key).to_i64(other)

    get_num : Val, Str, F64 -> F64
    get_num = |v, key, other| v.get(key).to_f64(other)

    get_bool : Val, Str, Bool -> Bool
    get_bool = |v, key, other| v.get(key).to_bool(other)

    has_key : Val, Str -> Bool
    has_key = |v, key| v.has_key(key)

    items : Val -> List(Val)
    items = |v| v.items()

    entries : Val -> List((Str, Val))
    entries = |v| v.entries()

    len : Val -> U64
    len = |v| v.len()

    at : Val, i -> Val where [i.encoder_for : Val.Enc -> (i, Val.ESt -> Try(Val.ESt, []))]
    at = |v, i| v.at(i)

    ## ---- Changing values (each gives a new one) ----
    set : Val, Str, Val -> Val
    set = |v, key, x| v.set(key, x)

    ## Both maps in one; where both have a key, the second counts.
    merge : Val, Val -> Val
    merge = |a, b| b.entries().fold(a, |m, (k, v)| m.set(k, v))

    push : Val, Val -> Val
    push = |v, x| v.append(x)

    ## The first when it is something other than null and "", else the second.
    coalesce : Val, Val -> Val
    coalesce = |a, b| if a.is_null() or a == "" { b } else { a }

    ## A list sorted by what `key` gives: `Lyn.sort_by(products, |p| p.price)`.
    sort_by : List(a), (a -> k) -> List(a) where [k.encoder_for : Val.Enc -> (k, Val.ESt -> Try(Val.ESt, []))]
    sort_by = |l, key| Val.sorted(l, key)

    ## ---- Texts ----
    to_json : Val -> Str
    to_json = |v| v.to_json()

    ## JSON as a value; null when it isn't JSON.
    parse_json : Str -> Val
    parse_json = |s| match Val.parse_json(s) {
        Ok(v) => v
        Err(_) => Null
    }

    ## Names of classes with blanks between, without the empty ones.
    classes : List(Str) -> Str
    classes = |l| Str.join_with(l.keep_if(|c| !c.trim().is_empty()), " ")

    ## 123456 -> "1,234.56": an amount in cents
    format_money : I64 -> Str
    format_money = |cents| {
        abs = if cents < 0 { 0 - cents } else { cents }
        rest = abs % 100
        zero = if rest < 10 { "0" } else { "" }
        sign = if cents < 0 { "-" } else { "" }
        "${sign}${Lyn.thousands(abs // 100)}.${zero}${rest.to_str()}"
    }

    thousands : I64 -> Str
    thousands = |n| {
        digits = n.to_str().to_utf8()
        count = digits.len()
        var $out = []
        var $i = 0.U64
        for d in digits {
            if $i > 0 and (count - $i) % 3 == 0 and d != 45 and !($i == 1 and digits.first() == Ok(45)) { $out = $out.append(44) }
            $out = $out.append(d)
            $i = $i + 1
        }
        Str.from_utf8_lossy($out)
    }

    ## ---- The page ----
    page_title! : Str => {}
    page_title! = |s| {
        _ = Host.call!("page.title", Val.json_text(s))
        {}
    }

    ## `<meta name="..." content="...">`; both are escaped.
    page_meta! : Str, Str => {}
    page_meta! = |name, content| {
        _ = Host.call!("page.meta", Val.to_json(List([Str(name), Str(content)])))
        {}
    }

    page_stylesheet! : Str => {}
    page_stylesheet! = |href| {
        _ = Host.call!("page.stylesheet", Val.json_text(href))
        {}
    }

    ## Ends the request with this status and message: `Lyn.throw!(404, "There is no such order")`.
    throw! : I64, Str => a
    throw! = |status, message| {
        _ = Host.call!("throw", Val.to_json(List([Int(status), Str(message)])))
        crash "Lyn.throw! ends the request"
    }

    ## Ends the request with 422 and says beside each field what is wrong:
    ## `Lyn.invalid!([("email", "This isn't an address"), ("name", "Say who you are")])`.
    invalid! : List((Str, Str)) => a
    invalid! = |fields| {
        _ = Host.call!("invalid", Val.to_json(List([Map(fields.map(|(k, m)| (k, Str(m))))])))
        crash "Lyn.invalid! ends the request"
    }

    ## How a tab of the Admin Console looks: its name, an icon, its place (the smallest number is first) and a line
    ## about it. Call it in a function with `# @Init`.
    admin_group! : Str, Str, I64, Str => {}
    admin_group! = |name, icon, order, about| {
        _ = Host.call!("admin.group", Val.to_json(List([Str(name), Str(icon), Int(order), Str(about)])))
        {}
    }

    ## A line in the log of the server.
    ## Where the app is, for an error that is said later: the compiler of Lyn writes it before each statement
    at! : Str => {}
    at! = |place| {
        _ = Host.call!("at", place)
        {}
    }

    log! : Str => {}
    log! = |s| {
        _ = Host.call!("log", Val.json_text(s))
        {}
    }

    ## Now, in seconds since 1970.
    now! : {} => I64
    now! = |{}| Val.from_host(Host.call!("time.now", "[]")).to_i64(0)

    ## "2026-12-30", in the time zone of the server.
    today! : {} => Str
    today! = |{}| Val.from_host(Host.call!("time.today", "[]")).to_str()

    ## A date so many days later; "" when it isn't a date.
    add_days! : Str, I64 => Str
    add_days! = |date, days| Val.from_host(Host.call!("time.add_days", Val.to_json(List([Str(date), Int(days)])))).to_str()
}
