import Host
import Val

Env := [].{
    ## A setting from .env or the environment, or what you give for when it isn't there.
    get! : Str, Str => Str
    get! = |name, other| Val.from_host(Host.call!("env.get", Val.to_json(List([Str(name), Str(other)])))).to_str()
}
