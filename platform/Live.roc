import Host
import Val

## News for the pages that are open.
Live := [].{
    ## Who may listen to a channel: "public", "auth" or a permission. Without this nobody may.
    allow! : Str, Str => {}
    allow! = |channel, who| {
        _ = Host.call!("live.allow", Val.to_json(List([Str(channel), Str(who)])))
        {}
    }

    publish! : Str, Val => {}
    publish! = |channel, v| {
        _ = Host.call!("live.publish", Val.to_json(List([Str(channel), v])))
        {}
    }
}
