import Host
import Val

Cache := [].{
    ask! : Str, List(Val) => Val
    ask! = |what, args| Val.from_host(Host.call!(what, Val.to_json(List(args))))

    ## Null when it isn't there or too old.
    get! : Str => Val
    get! = |key| Cache.ask!("cache.get", [Str(key)])

    set! : Str, Val, I64 => {}
    set! = |key, v, seconds| {
        _ = Cache.ask!("cache.set", [Str(key), v, Int(seconds)])
        {}
    }

    del! : Str => {}
    del! = |key| {
        _ = Cache.ask!("cache.del", [Str(key)])
        {}
    }
}
