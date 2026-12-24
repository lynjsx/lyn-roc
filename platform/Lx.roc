import Val
import Html

## What the compiler writes for markup. Nothing here is for apps. The marks (characters 1 to 3) are read by
## src/lyn_roc.c, which draws attributes and components and collects what the browser needs.
Lx := [].{
    html : List(Str) -> Html
    html = |parts| Markup(Str.join_with(parts, ""))

    ## Something between tags.
    show : a -> Str where [a.encoder_for : Val.Enc -> (a, Val.ESt -> Try(Val.ESt, []))]
    show = |x| Lx.show_val(Val.from(x))

    show_val : Val -> Str
    show_val = |v| match v {
        Null => ""
        Bool(_) => ""
        Str(s) => Html.escape(s)
        Markup(s) => s
        List(l) => Str.join_with(l.map(|one| Lx.show_val(one)), "")
        Map(_) => ""
        _ => v.to_str()
    }

    ## The same in a part that the browser draws: markup made by a function stands in an element of its own there.
    show_in : a -> Str where [a.encoder_for : Val.Enc -> (a, Val.ESt -> Try(Val.ESt, []))]
    show_in = |x| Lx.show_in_val(Val.from(x))

    show_in_val : Val -> Str
    show_in_val = |v| match v {
        Markup(s) => "<lyn-html style=\"display:contents\" data-pe-html=\"\">${s}</lyn-html>"
        List(l) => Str.join_with(l.map(|one| Lx.show_in_val(one)), "")
        _ => Lx.show_val(v)
    }

    ## A component in a part that the browser draws: it stays what it is while the part around it changes.
    part : List(Str) -> Str
    part = |l| "<lyn-part style=\"display:contents\">${Str.join_with(l, "")}</lyn-part>"

    mark : Str, Str, Str -> Str
    mark = |kind, name, json| Str.join_with(["\u(1)", kind, name, "\u(3)", json, "\u(2)"], "")

    attr : Str, a -> Str where [a.encoder_for : Val.Enc -> (a, Val.ESt -> Try(Val.ESt, []))]
    attr = |name, x| Lx.mark("A", name, Val.from(x).to_json())

    ## A value that browser code reads.
    cap : Str, a -> Str where [a.encoder_for : Val.Enc -> (a, Val.ESt -> Try(Val.ESt, []))]
    cap = |key, x| Lx.mark("K", key, Val.from(x).to_json())

    area : a -> Str where [a.encoder_for : Val.Enc -> (a, Val.ESt -> Try(Val.ESt, []))]
    area = |x| Lx.mark("X", "", Val.from(x).to_json())

    select : a, List(Str) -> Str where [a.encoder_for : Val.Enc -> (a, Val.ESt -> Try(Val.ESt, []))]
    select = |x, inner| Str.join_with(["\u(1)S\u(3)", Val.from(x).to_json(), "\u(3)", Str.join_with(inner, ""), "\u(2)"], "")

    comp : Str, List((Str, Val)), List(Str) -> Str
    comp = |name, props, inner| Str.join_with(["\u(1)C", name, "\u(3)", Val.to_json(Map(props)), "\u(3)", Str.join_with(inner, ""), "\u(2)"], "")

    ## Row of values for one round of a loop that the browser draws.
    row : List(Val) -> Val
    row = |l| List(l)

    none : Val
    none = Null
}
