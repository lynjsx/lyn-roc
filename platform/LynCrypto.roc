import Host
import Val

LynCrypto := [].{
    ask! : Str, List(Val) => Val
    ask! = |what, args| Val.from_host(Host.call!(what, Val.to_json(List(args))))

    sha256! : Str => Str
    sha256! = |s| LynCrypto.ask!("crypto.sha256", [Str(s)]).to_str()

    hmac_sha256! : Str, Str => Str
    hmac_sha256! = |key, s| LynCrypto.ask!("crypto.hmac", [Str(key), Str(s)]).to_str()

    ## So many random bytes, written as hex.
    random_hex! : I64 => Str
    random_hex! = |bytes| LynCrypto.ask!("crypto.random", [Int(bytes)]).to_str()

    ## Compares two secrets in a time that says nothing about them.
    same! : Str, Str => Bool
    same! = |a, b| LynCrypto.ask!("crypto.same", [Str(a), Str(b)]).truthy()
}
