import Host
import Val

## The database. Values go into SQL only through `?`; the second argument is their list: `Lyn.arr([Lyn.int(3)])`,
## `Val.from([3])` or `[]`.
Db := [].{
    ask! : Str, Str, List(Val) => Val
    ask! = |what, sql, params| Val.from_host(Host.call!(what, Val.to_json(List([Str(sql), List(params)]))))

    ## All rows, as a list of maps.
    query! : Str, List(Val) => Val
    query! = |sql, params| Db.ask!("db.query", sql, params)

    ## The first row, or null.
    one! : Str, List(Val) => Val
    one! = |sql, params| Db.ask!("db.one", sql, params)

    ## The first column of the first row, or null.
    scalar! : Str, List(Val) => Val
    scalar! = |sql, params| match Db.ask!("db.one", sql, params) {
        Map(l) => match l.first() {
            Ok((_, v)) => v
            Err(_) => Null
        }
        _ => Null
    }

    ## How many rows it changed.
    exec! : Str, List(Val) => I64
    exec! = |sql, params| Db.ask!("db.exec", sql, params).to_i64(0)

    ## Like exec!, for a statement that may fail: the text of the database comes as `Err(SqlErr(text))` and the request
    ## goes on. `Err(SqlErr(_)) => Lyn.throw!(422, "This name is taken")`
    try_exec! : Str, List(Val) => Try(I64, [SqlErr(Str)])
    try_exec! = |sql, params| {
        got = Db.ask!("db.try", sql, params)
        if got.has_key("error") { Err(SqlErr(got.get("error").to_str())) } else { Ok(got.get("n").to_i64(0)) }
    }

    ## The id of the new row.
    insert! : Str, List(Val) => I64
    insert! = |sql, params| Db.ask!("db.insert", sql, params).to_i64(0)

    begin_tx! : {} => {}
    begin_tx! = |{}| {
        _ = Host.call!("db.begin", "[]")
        {}
    }

    commit_tx! : {} => {}
    commit_tx! = |{}| {
        _ = Host.call!("db.commit", "[]")
        {}
    }

    rollback_tx! : {} => {}
    rollback_tx! = |{}| {
        _ = Host.call!("db.rollback", "[]")
        {}
    }

    ## All or nothing: when `work!` gives `Err`, or the request ends with an error, nothing of it stays.
    transaction! : ({} => Try(a, err)) => Try(a, err)
    transaction! = |work!| {
        Db.begin_tx!({})
        got = work!({})
        match got {
            Ok(_) => Db.commit_tx!({})
            Err(_) => Db.rollback_tx!({})
        }
        got
    }
}
