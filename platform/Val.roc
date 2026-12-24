## A value of an app: what comes from a request, from the database, from state, and what goes to the browser.
## It is one of null, a boolean, a whole number, a number, a text, a list, a map (its keys keep their order) or
## markup. Text is always text: Lyn never looks into a text to see whether it could be something else.
Val := [Null, Bool(Bool), Int(I64), Num(F64), Str(Str), List(List(Val)), Map(List((Str, Val))), Markup(Str)].{

    ESt := { out : Val }

    EList := { items : List(Val) }

    EFields := { fields : List((Str, Val)) }

    ## How `Val.from` reads any value of Roc.
    Enc := [Plain].{
        rename_field : Enc, Str -> Str
        rename_field = |_, s| s

        encode_str : Str, ESt -> Try(ESt, _err)
        encode_str = |s, _st| Ok(ESt.{ out: Str(s) })

        encode_i8 : I8, ESt -> Try(ESt, _err)
        encode_i8 = |i, _st| Ok(ESt.{ out: Int(i.to_i64()) })

        encode_i16 : I16, ESt -> Try(ESt, _err)
        encode_i16 = |i, _st| Ok(ESt.{ out: Int(i.to_i64()) })

        encode_i32 : I32, ESt -> Try(ESt, _err)
        encode_i32 = |i, _st| Ok(ESt.{ out: Int(i.to_i64()) })

        encode_i64 : I64, ESt -> Try(ESt, _err)
        encode_i64 = |i, _st| Ok(ESt.{ out: Int(i) })

        encode_u8 : U8, ESt -> Try(ESt, _err)
        encode_u8 = |i, _st| Ok(ESt.{ out: Int(i.to_i64()) })

        encode_u16 : U16, ESt -> Try(ESt, _err)
        encode_u16 = |i, _st| Ok(ESt.{ out: Int(i.to_i64()) })

        encode_u32 : U32, ESt -> Try(ESt, _err)
        encode_u32 = |i, _st| Ok(ESt.{ out: Int(i.to_i64()) })

        encode_u64 : U64, ESt -> Try(ESt, _err)
        encode_u64 = |i, _st| Ok(ESt.{ out: match i.to_i64_try() { Ok(w) => Int(w)
            Err(_) => Num(i.to_f64()) } })

        encode_f32 : F32, ESt -> Try(ESt, _err)
        encode_f32 = |i, _st| Ok(ESt.{ out: Num(i.to_f64()) })

        encode_f64 : F64, ESt -> Try(ESt, _err)
        encode_f64 = |i, _st| Ok(ESt.{ out: Num(i) })

        encode_dec : Dec, ESt -> Try(ESt, _err)
        encode_dec = |i, _st| Ok(ESt.{ out: match i.floor_to_i64_try() { Ok(w) => if w.to_dec() == i { Int(w) } else { Num(i.to_f64()) }
            Err(_) => Num(i.to_f64()) } })

        encode_bool : Bool, ESt -> Try(ESt, _err)
        encode_bool = |i, _st| Ok(ESt.{ out: Bool(i) })

        encode_list : ESt, U64, (EList, (EList, (ESt -> Try(ESt, err)) -> Try(EList, err)) -> Try(EList, err)) -> Try(ESt, err)
        encode_list = |_st, n, write| {
            done = write(EList.{ items: List.with_capacity(n) }, |l, one| {
                st = one(ESt.{ out: Null })?
                Ok(EList.{ items: l.items.append(st.out) })
            })?
            Ok(ESt.{ out: List(done.items) })
        }

        encode_tuple : ESt, U64, (EList, (EList, (ESt -> Try(ESt, err)) -> Try(EList, err)) -> Try(EList, err)) -> Try(ESt, err)
        encode_tuple = |st, n, write| Enc.encode_list(st, n, write)

        encode_record : ESt, U64, (EFields, (EFields, Str, (ESt -> Try(ESt, err)) -> Try(EFields, err)) -> Try(EFields, err)) -> Try(ESt, err)
        encode_record = |_st, _n, write| {
            done = write(EFields.{ fields: [] }, |l, name, one| {
                st = one(ESt.{ out: Null })?
                Ok(EFields.{ fields: l.fields.append((name, st.out)) })
            })?
            Ok(ESt.{ out: Map(done.fields) })
        }

        ## A tag without anything in it is its name (True and False are the booleans); with something in it, it is what is in it.
        encode_tag : ESt, Str, U64, (EList, (EList, (ESt -> Try(ESt, err)) -> Try(EList, err)) -> Try(EList, err)) -> Try(ESt, err)
        encode_tag = |st, tag, n, write| {
            if n == 0 { return Ok(ESt.{ out: if tag == "True" { Bool(True) } else if tag == "False" { Bool(False) } else { Str(tag) } }) }
            got = Enc.encode_list(st, n, write)?
            if n == 1 {
                match got.out {
                    List(l) => Ok(ESt.{ out: l.first() ?? Null })
                    other => Ok(ESt.{ out: other })
                }
            } else {
                Ok(got)
            }
        }
    }

    from_quote : Str -> Try(Val, [BadQuotedBytes(Str)])
    from_quote = |s| Ok(Val.Str(s))

    from_numeral : Numeral -> Try(Val, [InvalidNumeral(Str)])
    from_numeral = |n|
        match I64.from_numeral(n) {
            Ok(i) => Ok(Val.Int(i))
            Err(_) =>
                match F64.from_numeral(n) {
                    Ok(f) => Ok(Val.Num(f))
                    Err(e) => Err(e)
                }
        }

    encoder_for : Enc -> (Val, ESt -> Try(ESt, _err))
    encoder_for = |_| |v, _st| Ok(ESt.{ out: v })

    ## Any value of Roc as a Val: `Val.from({ title: "Tea", price: 3 })`. The fields of a record come in the order
    ## of the alphabet; `Lyn.obj` keeps the order they are written in.
    from : a -> Val where [a.encoder_for : Enc -> (a, ESt -> Try(ESt, []))]
    from = |x| {
        Shape : a
        enc = Shape.encoder_for(Enc.Plain)
        Ok(st) = enc(x, ESt.{ out: Null })
        st.out
    }

    ## ---- What it is ----

    is_null : Val -> Bool
    is_null = |v| match v {
        Null => True
        _ => False
    }

    ## Is it something? Not null, False, 0, an empty text, an empty list or an empty map.
    truthy : Val -> Bool
    truthy = |v| match v {
        Null => False
        Bool(b) => b
        Int(i) => i != 0
        Num(f) => !(f.is_zero() or f.is_nan())
        Str(s) => !s.is_empty()
        List(l) => !l.is_empty()
        Map(l) => !l.is_empty()
        Markup(s) => !s.is_empty()
    }

    not : Val -> Val
    not = |v| Bool(!v.truthy())

    is_same_kind : Val, Val -> Bool
    is_same_kind = |a, b| match (a, b) {
        (Null, Null) => True
        (Bool(_), Bool(_)) => True
        (Int(_), Int(_)) => True
        (Int(_), Num(_)) => True
        (Num(_), Int(_)) => True
        (Num(_), Num(_)) => True
        (Str(_), Str(_)) => True
        (List(_), List(_)) => True
        (Map(_), Map(_)) => True
        (Markup(_), Markup(_)) => True
        _ => False
    }

    ## Two values are equal when they are of one kind and the same: the text "1" isn't the number 1.
    is_eq : Val, Val -> Bool
    is_eq = |a, b| match (a, b) {
        (Null, Null) => True
        (Bool(x), Bool(y)) => x == y
        (Int(x), Int(y)) => x == y
        (Int(x), Num(y)) => x.to_f64().is_float_eq(y)
        (Num(x), Int(y)) => y.to_f64().is_float_eq(x)
        (Num(x), Num(y)) => x.is_float_eq(y)
        (Str(x), Str(y)) => x == y
        (Markup(x), Markup(y)) => x == y
        (List(x), List(y)) => {
            if x.len() != y.len() { return False }
            var $i = 0.U64
            for one in x {
                other = y.get($i) ?? Null
                if !Val.is_eq(one, other) { return False }
                $i = $i + 1
            }
            True
        }
        (Map(x), Map(y)) => {
            if x.len() != y.len() { return False }
            for (k, one) in x {
                if !Val.has_key(b, k) { return False }
                if !Val.is_eq(one, Val.get(b, k)) { return False }
            }
            True
        }
        _ => False
    }

    ## -1, 0 or 1; texts by their characters, numbers by size. 2 for values that have no order.
    order : Val, Val -> I64
    order = |a, b| match (a, b) {
        (Int(x), Int(y)) => if x < y { -1 } else if x > y { 1 } else { 0 }
        (Str(x), Str(y)) => Val.order_text(x, y)
        _ => {
            if !(Val.is_number(a) and Val.is_number(b)) { return 2 }
            x = Val.to_f64(a, 0)
            y = Val.to_f64(b, 0)
            if x < y { -1 } else if x > y { 1 } else if x.is_float_eq(y) { 0 } else { 2 }
        }
    }

    order_text : Str, Str -> I64
    order_text = |x, y| {
        a = x.to_utf8()
        b = y.to_utf8()
        n = if a.len() < b.len() { a.len() } else { b.len() }
        var $i = 0.U64
        while $i < n {
            p = a.get($i) ?? 0
            q = b.get($i) ?? 0
            if p < q { return -1 }
            if p > q { return 1 }
            $i = $i + 1
        }
        if a.len() < b.len() { -1 } else if a.len() > b.len() { 1 } else { 0 }
    }

    is_gt : Val, Val -> Bool
    is_gt = |a, b| Val.order(a, b) == 1

    is_gte : Val, Val -> Bool
    is_gte = |a, b| { o = Val.order(a, b)
        o == 0 or o == 1 }

    is_lt : Val, Val -> Bool
    is_lt = |a, b| Val.order(a, b) == -1

    is_lte : Val, Val -> Bool
    is_lte = |a, b| { o = Val.order(a, b)
        o == 0 or o == -1 }

    is_number : Val -> Bool
    is_number = |v| match v {
        Int(_) => True
        Num(_) => True
        _ => False
    }

    ## ---- As a value of Roc ----

    ## As text: numbers as they are read, null as "", lists with commas between.
    to_str : Val -> Str
    to_str = |v| match v {
        Null => ""
        Bool(b) => if b { "true" } else { "false" }
        Int(i) => i.to_str()
        Num(f) => Val.number_text(f)
        Str(s) => s
        List(l) => Str.join_with(l.map(|x| x.to_str()), ",")
        Map(_) => v.to_json()
        Markup(m) => m
    }

    ## The digits of a number as the browser writes them.
    number_text : F64 -> Str
    number_text = |f| {
        if f.is_nan() { return "NaN" }
        if f.is_infinite() { return if f.is_negative() { "-Infinity" } else { "Infinity" } }
        if f.is_zero() { return "0" }
        neg = f.is_negative()
        s = f.abs().to_str().with_ascii_lowercased()
        { before, after } = s.split_first("e") ?? { before: s, after: "0" }
        point = before.split_first(".") ?? { before: before, after: "" }
        exp = I64.from_str(after.drop_prefix("+")) ?? 0
        whole = point.before.to_utf8()
        frac = point.after.to_utf8()
        ## digits without zeros in front; `at` is where the point stands
        var $digits = whole.concat(frac)
        var $at = whole.len().to_i64_wrap() + exp
        while ($digits.first() ?? 49) == 48 {
            $digits = $digits.drop_first(1)
            $at = $at - 1
        }
        while ($digits.last() ?? 49) == 48 {
            $digits = $digits.drop_last(1)
        }
        n = $digits.len().to_i64_wrap()
        text = Str.from_utf8_lossy($digits)
        out = if $at > 21 or $at < -5 {
            e = $at - 1
            head = Str.from_utf8_lossy($digits.take_first(1))
            rest = Str.from_utf8_lossy($digits.drop_first(1))
            sign = if e < 0 { "-" } else { "+" }
            dot = if rest.is_empty() { "" } else { "." }
            "${head}${dot}${rest}e${sign}${e.abs().to_str()}"
        } else if $at <= 0 {
            "0.${"0".repeat($at.negate().to_u64_wrap())}${text}"
        } else if $at >= n {
            "${text}${"0".repeat(($at - n).to_u64_wrap())}"
        } else {
            "${Str.from_utf8_lossy($digits.take_first($at.to_u64_wrap()))}.${Str.from_utf8_lossy($digits.drop_first($at.to_u64_wrap()))}"
        }
        if neg { "-${out}" } else { out }
    }

    ## A whole number; text that starts with digits counts, everything else gives `other`.
    to_i64 : Val, I64 -> I64
    to_i64 = |v, other| match v {
        Int(i) => i
        Num(f) => Val.trunc(f, other)
        Bool(b) => if b { 1 } else { 0 }
        Str(s) => match Val.read_number(s) {
            Int(i) => i
            Num(f) => Val.trunc(f, other)
            _ => other
        }
        _ => other
    }

    trunc : F64, I64 -> I64
    trunc = |f, other| if f.is_negative() { f.ceiling_to_i64_try() ?? other } else { f.floor_to_i64_try() ?? other }

    to_f64 : Val, F64 -> F64
    to_f64 = |v, other| match v {
        Int(i) => i.to_f64()
        Num(f) => f
        Bool(b) => if b { 1 } else { 0 }
        Str(s) => match Val.read_number(s) {
            Int(i) => i.to_f64()
            Num(f) => f
            _ => other
        }
        _ => other
    }

    to_bool : Val, Bool -> Bool
    to_bool = |v, other| match v {
        Null => other
        Str(s) => if s == "false" or s == "0" { False } else { !s.is_empty() }
        _ => v.truthy()
    }

    ## The number a text starts with, or null.
    read_number : Str -> Val
    read_number = |text| {
        bytes = text.trim().to_utf8()
        n = bytes.len()
        lead = bytes.get(0) ?? 0
        start = if lead == 43 or lead == 45 { 1.U64 } else { 0 }
        var $i = start
        while $i < n and Val.is_digit(bytes.get($i) ?? 0) { $i = $i + 1 }
        whole = $i
        var $end = $i
        if (bytes.get($i) ?? 0) == 46 {
            $i = $i + 1
            while $i < n and Val.is_digit(bytes.get($i) ?? 0) { $i = $i + 1 }
            if $i > whole + 1 { $end = $i }
        }
        if whole == start and $end == whole { return Null }
        e = bytes.get($end) ?? 0
        if e == 101 or e == 69 {
            sign = bytes.get($end + 1) ?? 0
            from_ = if sign == 43 or sign == 45 { $end + 2 } else { $end + 1 }
            $i = from_
            while $i < n and Val.is_digit(bytes.get($i) ?? 0) { $i = $i + 1 }
            if $i > from_ { $end = $i }
        }
        clean = Str.from_utf8_lossy(bytes.sublist({ start: if lead == 43 { 1 } else { 0 }, len: $end - (if lead == 43 { 1 } else { 0 }) }))
        if $end == whole {
            match I64.from_str(clean) {
                Ok(i) => return Int(i)
                Err(_) => {}
            }
        }
        fixed = if whole == start { clean.replace_first(".", "0.") } else { clean }
        match F64.from_str(fixed) {
            Ok(f) => Num(f)
            Err(_) => Null
        }
    }

    is_digit : U8 -> Bool
    is_digit = |b| b >= 48 and b <= 57

    ## ---- Counting. Numbers count; with a text on one side, + puts the two behind each other ----

    plus : Val, Val -> Val
    plus = |a, b| match (a, b) {
        (Int(x), Int(y)) => match x.plus_try(y) {
            Ok(n) => Int(n)
            Err(_) => Num(x.to_f64() + y.to_f64())
        }
        (Str(x), _) => Str(x.concat(b.to_str()))
        (_, Str(y)) => Str(a.to_str().concat(y))
        _ => Val.tidy(Num(a.to_f64(0) + b.to_f64(0)))
    }

    minus : Val, Val -> Val
    minus = |a, b| match (a.as_number(), b.as_number()) {
        (Int(x), Int(y)) => match x.minus_try(y) {
            Ok(n) => Int(n)
            Err(_) => Num(x.to_f64() - y.to_f64())
        }
        (x, y) => Val.tidy(Num(x.to_f64(0) - y.to_f64(0)))
    }

    times : Val, Val -> Val
    times = |a, b| match (a.as_number(), b.as_number()) {
        (Int(x), Int(y)) => match x.times_try(y) {
            Ok(n) => Int(n)
            Err(_) => Num(x.to_f64() * y.to_f64())
        }
        (x, y) => Val.tidy(Num(x.to_f64(0) * y.to_f64(0)))
    }

    ## Dividing by 0 gives null.
    div_by : Val, Val -> Val
    div_by = |a, b| {
        y = b.to_f64(0)
        if y.is_zero() { Null } else { Val.tidy(Num(a.to_f64(0) / y)) }
    }

    div_trunc_by : Val, Val -> Val
    div_trunc_by = |a, b| match (a.as_number(), b.as_number()) {
        (Int(x), Int(y)) => if y == 0 { Null } else if y == -1 { Val.negate(Int(x)) } else { Int(x // y) }
        (x, y) => {
            d = y.to_f64(0)
            if d.is_zero() { return Null }
            q = x.to_f64(0) / d
            Int(Val.trunc(q, 0))
        }
    }

    rem_by : Val, Val -> Val
    rem_by = |a, b| match (a.as_number(), b.as_number()) {
        (Int(x), Int(y)) => if y == 0 { Null } else if y == -1 { Int(0) } else { Int(x % y) }
        (x, y) => {
            d = y.to_f64(0)
            if d.is_zero() { Null } else { Val.tidy(Num(x.to_f64(0).rem_by(d))) }
        }
    }

    negate : Val -> Val
    negate = |a| Val.minus(Int(0), a)

    abs : Val -> Val
    abs = |a| if Val.is_lt(a.as_number(), Int(0)) { a.negate() } else { a.as_number() }

    as_number : Val -> Val
    as_number = |v| match v {
        Int(_) => v
        Num(_) => v
        Bool(b) => Int(if b { 1 } else { 0 })
        Str(s) => match Val.read_number(s) {
            Null => Int(0)
            n => n
        }
        _ => Int(0)
    }

    ## 2.0 is the whole number 2
    tidy : Val -> Val
    tidy = |v| match v {
        Num(f) => if f.is_finite() and f.abs() < 9007199254740992 {
            i = Val.trunc(f, 0)
            if i.to_f64().is_float_eq(f) { Int(i) } else { v }
        } else { v }
        _ => v
    }

    ## ---- Lists and maps ----

    ## The field of a map; null when it isn't there.
    get : Val, Str -> Val
    get = |v, key| match v {
        Map(l) => {
            for (k, x) in l {
                if k == key { return x }
            }
            Null
        }
        List(l) => match U64.from_str(key) {
            Ok(i) => l.get(i) ?? Null
            Err(_) => Null
        }
        _ => Null
    }

    ## An item of a list, counted from 0; null when it isn't there. The number may be a Val: `names.at(open)`.
    at : Val, i -> Val where [i.encoder_for : Enc -> (i, ESt -> Try(ESt, []))]
    at = |v, i| match (v, Val.from(i)) {
        (List(l), Int(n)) => if n < 0 { Null } else { l.get(n.to_u64_wrap()) ?? Null }
        _ => Null
    }

    has_key : Val, Str -> Bool
    has_key = |v, key| match v {
        Map(l) => l.any(|(k, _)| k == key)
        _ => False
    }

    ## The map with this field changed; a new field goes to the end.
    set : Val, Str, Val -> Val
    set = |v, key, x| {
        old = match v {
            Map(l) => l
            Null => []
            List(_) => {
                crash "A list has no keys, so \"${key}\" can't be set in it. Its places are changed with map"
            }
            _ => {
                crash "\"${key}\" can't be set in a value that is no map"
            }
        }
        if old.any(|(k, _)| k == key) {
            Map(old.map(|(k, o)| if k == key { (k, x) } else { (k, o) }))
        } else {
            Map(old.append((key, x)))
        }
    }

    items : Val -> List(Val)
    items = |v| match v {
        List(l) => l
        _ => []
    }

    entries : Val -> List((Str, Val))
    entries = |v| match v {
        Map(l) => l
        _ => []
    }

    ## Items of a list, fields of a map, bytes of a text.
    len : Val -> U64
    len = |v| match v {
        List(l) => l.len()
        Map(l) => l.len()
        Str(s) => s.count_utf8_bytes()
        _ => 0
    }

    is_empty : Val -> Bool
    is_empty = |v| !v.truthy()

    first : Val -> Val
    first = |v| v.items().first() ?? Null

    last : Val -> Val
    last = |v| v.items().last() ?? Null

    append : Val, Val -> Val
    append = |v, x| match v {
        List(l) => List(l.append(x))
        Null => List([x])
        Map(_) => {
            crash "Nothing can be appended to a map. Set a key: set(\"name\", value)"
        }
        _ => {
            crash "Something can be appended to a list only"
        }
    }

    concat : Val, Val -> Val
    concat = |a, b| match (a, b) {
        (List(x), List(y)) => List(x.concat(y))
        _ => Str(a.to_str().concat(b.to_str()))
    }

    map : Val, (Val -> b) -> List(b)
    map = |v, f| v.items().map(f)

    map_with_index : Val, (Val, U64 -> b) -> List(b)
    map_with_index = |v, f| v.items().map_with_index(f)

    keep_if : Val, (Val -> Bool) -> List(Val)
    keep_if = |v, f| v.items().keep_if(f)

    drop_if : Val, (Val -> Bool) -> List(Val)
    drop_if = |v, f| v.items().drop_if(f)

    count_if : Val, (Val -> Bool) -> U64
    count_if = |v, f| v.items().count_if(f)

    ## Sorted by what `key` gives: texts by their bytes, everything else as numbers. `tasks.sort_by(|t| t.get("title"))`
    sort_by : Val, (Val -> k) -> List(Val) where [k.encoder_for : Enc -> (k, ESt -> Try(ESt, []))]
    sort_by = |v, key| Val.sorted(v.items(), key)

    ## The same for any list.
    sorted : List(a), (a -> k) -> List(a) where [k.encoder_for : Enc -> (k, ESt -> Try(ESt, []))]
    sorted = |l, key| {
        pairs = l.map(|x| (Val.from(key(x)), x))
        pairs.sort_with(|(a, _), (b, _)| {
            o = Val.order(a, b)
            if o < 0 { Before } else if o > 0 { After } else { Same }
        }).map(|(_, x)| x)
    }

    any : Val, (Val -> Bool) -> Bool
    any = |v, f| v.items().any(f)

    all : Val, (Val -> Bool) -> Bool
    all = |v, f| v.items().all(f)

    ## ---- Texts ----

    contains : Val, Val -> Bool
    contains = |v, x| match v {
        List(l) => l.any(|o| Val.is_eq(o, x))
        _ => v.to_str().contains(x.to_str())
    }

    starts_with : Val, Str -> Bool
    starts_with = |v, s| v.to_str().starts_with(s)

    ends_with : Val, Str -> Bool
    ends_with = |v, s| v.to_str().ends_with(s)

    trim : Val -> Str
    trim = |v| v.to_str().trim()

    with_ascii_lowercased : Val -> Str
    with_ascii_lowercased = |v| v.to_str().with_ascii_lowercased()

    with_ascii_uppercased : Val -> Str
    with_ascii_uppercased = |v| v.to_str().with_ascii_uppercased()

    ## ---- JSON ----

    ## The name of the field that carries markup to the browser. A map of the app can't have it: it is left out.
    markup_key : Str
    markup_key = "\u(1)html"

    json_text : Str -> Str
    json_text = |s| {
        var $out = List.with_capacity(s.count_utf8_bytes() + 2).append(34.U8)
        for b in s.to_utf8() {
            if b >= 32 {
                if b == 34 or b == 92 { $out = $out.append(92) }
                $out = $out.append(b)
            } else if b == 10 {
                $out = $out.append(92).append(110)
            } else {
                low = b % 16
                $out = $out.append(92).append(117).append(48).append(48).append(48 + b // 16).append(if low < 10 { 48 + low } else { 87 + low })
            }
        }
        Str.from_utf8_lossy($out.append(34))
    }

    to_json : Val -> Str
    to_json = |v| match v {
        Null => "null"
        Bool(b) => if b { "true" } else { "false" }
        Int(i) => i.to_str()
        Num(f) => if f.is_finite() {
            s = Val.number_text(f)
            if s.contains(".") or s.contains("e") { s } else { "${s}.0" }
        } else { "null" }
        Str(s) => Val.json_text(s)
        List(l) => "[${Str.join_with(l.map(|x| Val.to_json(x)), ",")}]"
        Map(l) => {
            fields = l.keep_if(|(k, _)| k != Val.markup_key).map(|(k, x)| "${Val.json_text(k)}:${Val.to_json(x)}")
            "{${Str.join_with(fields, ",")}}"
        }
        Markup(s) => "{\"\\u0001html\":${Val.json_text(s)}}"
    }

    ## JSON as a value; `Err(BadJson)` when the text isn't JSON. A field that is there twice counts once, the last.
    parse_json : Str -> Try(Val, [BadJson])
    parse_json = |text| {
        bytes = text.to_utf8()
        got = Val.read(bytes, Val.skip(bytes, 0), 0, False)?
        if Val.skip(bytes, got.next) == bytes.len() { Ok(got.val) } else { Err(BadJson) }
    }

    ## JSON of the host, which may carry markup.
    from_host : Str -> Val
    from_host = |text| {
        bytes = text.to_utf8()
        match Val.read(bytes, Val.skip(bytes, 0), 0, True) {
            Ok(got) => got.val
            Err(_) => Null
        }
    }

    skip : List(U8), U64 -> U64
    skip = |bytes, start| {
        var $i = start
        while Val.is_space(bytes.get($i) ?? 0) { $i = $i + 1 }
        $i
    }

    is_space : U8 -> Bool
    is_space = |b| b == 32 or b == 10 or b == 13 or b == 9

    read : List(U8), U64, U64, Bool -> Try({ val : Val, next : U64 }, [BadJson])
    read = |bytes, i, depth, host| {
        if depth > 512 { return Err(BadJson) }
        b = bytes.get(i) ?? 0
        if b == 34 {
            s = Val.read_text(bytes, i + 1)?
            Ok({ val: Str(s.text), next: s.next })
        } else if b == 123 {
            var $l = []
            var $i = Val.skip(bytes, i + 1)
            if (bytes.get($i) ?? 0) == 125 { return Ok({ val: Map([]), next: $i + 1 }) }
            while True {
                if (bytes.get($i) ?? 0) != 34 { return Err(BadJson) }
                k = Val.read_text(bytes, $i + 1)?
                $i = Val.skip(bytes, k.next)
                if (bytes.get($i) ?? 0) != 58 { return Err(BadJson) }
                x = Val.read(bytes, Val.skip(bytes, $i + 1), depth + 1, host)?
                $l = if $l.any(|(o, _)| o == k.text) { $l.map(|(o, was)| if o == k.text { (o, x.val) } else { (o, was) }) } else { $l.append((k.text, x.val)) }
                $i = Val.skip(bytes, x.next)
                c = bytes.get($i) ?? 0
                if c == 125 { break }
                if c != 44 { return Err(BadJson) }
                $i = Val.skip(bytes, $i + 1)
            }
            made = if host { Val.with_markup($l) } else { Map($l) }
            Ok({ val: made, next: $i + 1 })
        } else if b == 91 {
            var $l = []
            var $i = Val.skip(bytes, i + 1)
            if (bytes.get($i) ?? 0) == 93 { return Ok({ val: List([]), next: $i + 1 }) }
            while True {
                x = Val.read(bytes, $i, depth + 1, host)?
                $l = $l.append(x.val)
                $i = Val.skip(bytes, x.next)
                c = bytes.get($i) ?? 0
                if c == 93 { break }
                if c != 44 { return Err(BadJson) }
                $i = Val.skip(bytes, $i + 1)
            }
            Ok({ val: List($l), next: $i + 1 })
        } else if b == 45 or Val.is_digit(b) {
            Val.read_json_number(bytes, i)
        } else if b == 116 and Val.word(bytes, i, "true") {
            Ok({ val: Bool(True), next: i + 4 })
        } else if b == 102 and Val.word(bytes, i, "false") {
            Ok({ val: Bool(False), next: i + 5 })
        } else if b == 110 and Val.word(bytes, i, "null") {
            Ok({ val: Null, next: i + 4 })
        } else {
            Err(BadJson)
        }
    }

    with_markup : List((Str, Val)) -> Val
    with_markup = |l| match l {
        [(k, Str(s))] => if k == Val.markup_key { Markup(s) } else { Map(l) }
        _ => Map(l)
    }

    word : List(U8), U64, Str -> Bool
    word = |bytes, i, w| bytes.sublist({ start: i, len: w.count_utf8_bytes() }) == w.to_utf8()

    read_json_number : List(U8), U64 -> Try({ val : Val, next : U64 }, [BadJson])
    read_json_number = |bytes, start| {
        var $i = if (bytes.get(start) ?? 0) == 45 { start + 1 } else { start }
        first_digit = $i
        while Val.is_digit(bytes.get($i) ?? 0) { $i = $i + 1 }
        if $i == first_digit or ((bytes.get(first_digit) ?? 0) == 48 and $i > first_digit + 1) { return Err(BadJson) }
        var $whole = True
        if (bytes.get($i) ?? 0) == 46 {
            $whole = False
            at_ = $i + 1
            $i = at_
            while Val.is_digit(bytes.get($i) ?? 0) { $i = $i + 1 }
            if $i == at_ { return Err(BadJson) }
        }
        e = bytes.get($i) ?? 0
        if e == 101 or e == 69 {
            $whole = False
            sign = bytes.get($i + 1) ?? 0
            at_ = if sign == 43 or sign == 45 { $i + 2 } else { $i + 1 }
            $i = at_
            while Val.is_digit(bytes.get($i) ?? 0) { $i = $i + 1 }
            if $i == at_ { return Err(BadJson) }
        }
        s = Str.from_utf8_lossy(bytes.sublist({ start: start, len: $i - start }))
        if $whole {
            match I64.from_str(s) {
                Ok(n) => return Ok({ val: Int(n), next: $i })
                Err(_) => {}
            }
        }
        match F64.from_str(s) {
            Ok(f) => Ok({ val: Num(f), next: $i })
            Err(_) => Err(BadJson)
        }
    }

    read_text : List(U8), U64 -> Try({ text : Str, next : U64 }, [BadJson])
    read_text = |bytes, start| {
        n = bytes.len()
        var $i = start
        while $i < n and (bytes.get($i) ?? 34) != 34 and (bytes.get($i) ?? 92) != 92 { $i = $i + 1 }
        if $i >= n { return Err(BadJson) }
        if (bytes.get($i) ?? 0) == 34 { return Ok({ text: Str.from_utf8_lossy(bytes.sublist({ start: start, len: $i - start })), next: $i + 1 }) }
        var $out = bytes.sublist({ start: start, len: $i - start })
        while $i < n {
            b = bytes.get($i) ?? 0
            if b == 34 { return Ok({ text: Str.from_utf8_lossy($out), next: $i + 1 }) }
            if b == 92 {
                c = bytes.get($i + 1) ?? 0
                if c == 117 {
                    one = Val.hex4(bytes, $i + 2)?
                    $i = $i + 6
                    if one >= 0xD800 and one < 0xDC00 and (bytes.get($i) ?? 0) == 92 and (bytes.get($i + 1) ?? 0) == 117 {
                        two = Val.hex4(bytes, $i + 2)?
                        if two >= 0xDC00 and two < 0xE000 {
                            $i = $i + 6
                            $out = $out.concat(Val.utf8(0x10000 + (one - 0xD800) * 1024 + (two - 0xDC00)))
                        } else {
                            $out = $out.concat(Val.utf8(0xFFFD))
                        }
                    } else {
                        $out = $out.concat(Val.utf8(if one >= 0xD800 and one < 0xE000 { 0xFFFD } else { one }))
                    }
                } else {
                    plain = if c == 110 { 10.U8 } else if c == 116 { 9 } else if c == 114 { 13 } else if c == 98 { 8 } else if c == 102 { 12 } else if c == 34 or c == 92 or c == 47 { c } else { 0 }
                    if plain == 0 { return Err(BadJson) }
                    $out = $out.append(plain)
                    $i = $i + 2
                }
            } else {
                $out = $out.append(b)
                $i = $i + 1
            }
        }
        Err(BadJson)
    }

    hex4 : List(U8), U64 -> Try(U32, [BadJson])
    hex4 = |bytes, start| {
        var $n = 0.U32
        for k in [0.U64, 1, 2, 3] {
            b = bytes.get(start + k) ?? 0
            d = if Val.is_digit(b) { b - 48 } else if b >= 97 and b <= 102 { b - 87 } else if b >= 65 and b <= 70 { b - 55 } else { 255 }
            if d == 255 { return Err(BadJson) }
            $n = $n * 16 + d.to_u32()
        }
        Ok($n)
    }

    utf8 : U32 -> List(U8)
    utf8 = |c| if c < 0x80 {
        [c.to_u8_wrap()]
    } else if c < 0x800 {
        [(0xC0 + c // 64).to_u8_wrap(), (0x80 + c % 64).to_u8_wrap()]
    } else if c < 0x10000 {
        [(0xE0 + c // 4096).to_u8_wrap(), (0x80 + (c // 64) % 64).to_u8_wrap(), (0x80 + c % 64).to_u8_wrap()]
    } else {
        [(0xF0 + c // 262144).to_u8_wrap(), (0x80 + (c // 4096) % 64).to_u8_wrap(), (0x80 + (c // 64) % 64).to_u8_wrap(), (0x80 + c % 64).to_u8_wrap()]
    }

    to_inspect : Val -> Str
    to_inspect = |v| v.to_json()
}
