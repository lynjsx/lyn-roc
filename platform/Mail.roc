import Host
import Val

Mail := [].{
    ## To, subject, text. False when it couldn't be handed over.
    send! : Str, Str, Str => Bool
    send! = |to, subject, text| Val.from_host(Host.call!("mail.send", Val.to_json(List([Str(to), Str(subject), Str(text)])))).truthy()
}
