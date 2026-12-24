import Host
import Val

Http := [].{
    ask! : Str, List(Val) => Val
    ask! = |what, args| Val.from_host(Host.call!(what, Val.to_json(List(args))))

    ## The request: method, path, query, params, headers, cookies, body, files, ip.
    req! : {} => Val
    req! = |{}| Http.ask!("http.req", [])

    ## A part of the address, {id} in "/items/{id}".
    param! : Str => Str
    param! = |name| Http.ask!("http.param", [Str(name)]).to_str()

    ## What stands behind the ? of the address.
    query! : Str => Str
    query! = |name| Http.ask!("http.query", [Str(name)]).to_str()

    header! : Str => Str
    header! = |name| Http.ask!("http.header", [Str(name)]).to_str()

    body! : {} => Val
    body! = |{}| Http.ask!("http.body", [])

    files! : {} => Val
    files! = |{}| Http.ask!("http.files", [])

    get_cookie! : Str => Str
    get_cookie! = |name| Http.ask!("http.cookie", [Str(name)]).to_str()

    set_header! : Str, Str => {}
    set_header! = |name, value| {
        _ = Http.ask!("http.set_header", [Str(name), Str(value)])
        {}
    }

    set_status! : I64 => {}
    set_status! = |status| {
        _ = Http.ask!("http.status", [Int(status)])
        {}
    }

    ## Sends the visitor to another page of this site and ends the request. For an address of another site: `redirect_away!`.
    redirect! : Str => a
    redirect! = |url| {
        _ = Host.call!("http.redirect", Val.to_json(List([Str(url)])))
        crash "a redirect ends the request"
    }

    redirect_away! : Str => a
    redirect_away! = |url| {
        _ = Host.call!("http.redirect_away", Val.to_json(List([Str(url)])))
        crash "a redirect ends the request"
    }

    ## An answer that is no page: a status, a type ("text/csv") and its text. It ends the request.
    respond! : I64, Str, Str => a
    respond! = |status, kind, text| {
        _ = Host.call!("http.respond", Val.to_json(List([Int(status), Str(kind), Str(text)])))
        crash "an answer ends the request"
    }

    ## Rows as a file that the browser saves. It ends the request.
    csv! : Str, Val => a
    csv! = |file, rows| {
        _ = Host.call!("http.csv", Val.to_json(List([Str(file), rows])))
        crash "an answer ends the request"
    }
}
