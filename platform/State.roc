import Host
import Val

## State of a component. The name must be the name of the variable: `count = State.use!("count", 0)`.
## Only what comes from here (and what is worked out of it) changes in the browser.
State := [].{
    ## A value of this component. Every use of the component has its own.
    use! : Str, a => Val where [a.encoder_for : Val.Enc -> (a, Val.ESt -> Try(Val.ESt, []))]
    use! = |name, first| Val.from_host(Host.call!("state", Val.to_json(List([Str(name), Val.from(first)]))))

    ## A value that all components of the page share under `key`. The first one on the page says what it is.
    context! : Str, Str, a => Val where [a.encoder_for : Val.Enc -> (a, Val.ESt -> Try(Val.ESt, []))]
    context! = |name, key, first| Val.from_host(Host.call!("context", Val.to_json(List([Str(name), Str(key), Val.from(first)]))))

    ## A value that follows a live channel: `reload` is the server function that gives the value again.
    live! : Str, Str, a, Str => Val where [a.encoder_for : Val.Enc -> (a, Val.ESt -> Try(Val.ESt, []))]
    live! = |name, channel, first, reload| Val.from_host(Host.call!("live", Val.to_json(List([Str(name), Str(channel), Val.from(first), Str(reload)]))))
}
