import Host
import Val

## Files of the app, in storage/. Nobody can open them by an address unless `url!` made one.
Storage := [].{
    ask! : Str, List(Val) => Val
    ask! = |what, args| Val.from_host(Host.call!(what, Val.to_json(List(args))))

    put! : Str, Str => Bool
    put! = |path, text| Storage.ask!("storage.put", [Str(path), Str(text)]).truthy()

    ## Stores a file that came with the request: an item of `Http.files!({})`.
    put_upload! : Str, Val => Bool
    put_upload! = |path, file| Storage.ask!("storage.put_upload", [Str(path), file]).truthy()

    ## Null when it isn't there.
    get! : Str => Val
    get! = |path| Storage.ask!("storage.get", [Str(path)])

    del! : Str => Bool
    del! = |path| Storage.ask!("storage.del", [Str(path)]).truthy()

    ## An address that opens the file for so many seconds.
    url! : Str, I64 => Str
    url! = |path, seconds| Storage.ask!("storage.url", [Str(path), Int(seconds)]).to_str()
}
