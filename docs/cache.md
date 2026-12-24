# Cache

```roc
# ui/pages/index.lynroc
figures! : {} => Val
figures! = |{}| {
    kept = Cache.get!("figures")
    if !kept.is_null() { return kept }
    fresh = Lyn.obj([("made", Lyn.int(Lyn.now!({})))])
    Cache.set!("figures", fresh, 60)
    fresh
}

# @Page("/")
Index! : Val => Html
Index! = |_props| <p>{figures!({}).get("made")}</p>
```

`Cache.set!(key, value, seconds)`, `Cache.get!(key)` (null when it isn't there or too old), `Cache.del!(key)`.

`CACHE_DRIVER` says where: `memory`, `file` (in `.lyn-cache/data`), or `redis` at `REDIS_HOST` and `REDIS_PORT` for several servers. The connection to Redis is neither encrypted nor signed in: use one on the same computer or network only.

What belongs to one account needs the account in its key.
