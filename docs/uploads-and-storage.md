# Uploads and files

```roc
# ui/pages/photos.lynroc
# @Route("POST", "/photos")
# @RateLimit(20, 60)
upload! : {} => Val
upload! = |{}| {
    file = Http.files!({}).at(0)
    if file.is_null() { return Lyn.throw!(422, "Choose a file.") }
    if file.get("size") > 2000000 { return Lyn.throw!(413, "At most 2 MB, please.") }
    name = "photos/${LynCrypto.random_hex!(16)}"
    if !Storage.put_upload!(name, file) { return Lyn.throw!(422, "This kind of file can't be stored.") }
    Lyn.obj([("url", Lyn.str(Storage.url!(name, 3600))), ("type", file.get("type"))])
}

# @Page("/")
Photos! : Val => Html
Photos! = |_props| {
    <form method="post" action="/photos" enctype="multipart/form-data">
        <input type="file" name="photo" />
        <button>Upload</button>
    </form>
}
```

An item of `Http.files!({})` has `field`, `name`, `type` and `size`. The name comes from the visitor, so make your own, as here. The type is found by looking into the file, not believed.

`Storage.put_upload!` gives `False` for files that a browser would run, such as HTML and SVG.

| | |
|---|---|
| `Storage.put!("notes/1.txt", text)` | stores a text |
| `Storage.get!("notes/1.txt")` | the text, or null |
| `Storage.del!("notes/1.txt")` | |
| `Storage.url!("notes/1.txt", 3600)` | an address that opens the file for an hour, for everybody who has it |

The files are in `storage/`, which only the user of the server can read. Nothing there can be opened without an address from `Storage.url!`. Names with `..`, hidden files and names from the root are refused.

There is no storage on other computers (S3), and no work on pictures.
