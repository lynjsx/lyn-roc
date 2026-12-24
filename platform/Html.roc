import Val

## Markup. Only this type is put into a page as it is; every other value is text there and gets escaped.
Html := [Markup(Str)].{
    ## A text that is markup already. Everything in it must be escaped or your own: `Html.escape` for what isn't.
    raw : Str -> Html
    raw = |s| Markup(Html.clean(s))

    empty : Html
    empty = Markup("")

    ## A text as markup.
    text : Str -> Html
    text = |s| Markup(Html.escape(s))

    ## Several pieces of markup behind each other.
    join : List(Html) -> Html
    join = |l| Markup(Str.join_with(l.map(|h| h.out()), ""))

    out : Html -> Str
    out = |h| match h { Markup(s) => s }

    ## Lyn marks places in markup with the characters 1 to 3, which no page can have.
    clean : Str -> Str
    clean = |s| {
        bytes = s.to_utf8()
        if bytes.any(|b| b >= 1 and b <= 3) { Str.from_utf8_lossy(bytes.drop_if(|b| b >= 1 and b <= 3)) } else { s }
    }

    escape : Str -> Str
    escape = |s| {
        bytes = s.to_utf8()
        if !bytes.any(|b| b == 38 or b == 60 or b == 62 or b == 34 or b == 39 or (b >= 1 and b <= 3)) { return s }
        var $out = List.with_capacity(bytes.len() + 32)
        for b in bytes {
            if b == 38 {
                $out = $out.append(38).append(97).append(109).append(112).append(59)
            } else if b == 60 {
                $out = $out.append(38).append(108).append(116).append(59)
            } else if b == 62 {
                $out = $out.append(38).append(103).append(116).append(59)
            } else if b == 34 {
                $out = $out.append(38).append(113).append(117).append(111).append(116).append(59)
            } else if b == 39 {
                $out = $out.append(38).append(35).append(51).append(57).append(59)
            } else if b == 0 or b > 3 {
                $out = $out.append(b)
            }
        }
        Str.from_utf8_lossy($out)
    }

    ## An address for a link or a picture: addresses that run code (`javascript:` and the like) become about:blank.
    ## Attributes in markup get this by themselves.
    safe_url : Str -> Str
    safe_url = |url| {
        plain = Str.from_utf8_lossy(url.to_utf8().keep_if(|b| b > 32 and b != 127)).with_ascii_lowercased()
        match plain.split_first(":") {
            Err(_) => url
            Ok({ before, after: _ }) =>
                if before.to_utf8().any(|b| b == 47 or b == 63 or b == 35) {
                    url
                } else if ["http", "https", "mailto", "tel", "sms", "blob"].contains(before) {
                    url
                } else {
                    "about:blank"
                }
        }
    }

    is_eq : Html, Html -> Bool
    is_eq = |a, b| a.out() == b.out()

    encoder_for : Val.Enc -> (Html, Val.ESt -> Try(Val.ESt, _err))
    encoder_for = |_| |h, _st| Ok(Val.ESt.{ out: Markup(h.out()) })

    to_inspect : Html -> Str
    to_inspect = |h| h.out()
}
