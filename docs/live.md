# Live values

A value that follows what happens on the server, for all who have the page open:

```roc
# ui/pages/counter.lynroc
# @Rpc
# @Public
votes! : {} => I64
votes! = |{}| Db.scalar!("SELECT n FROM votes", []).to_i64(0)

# @Rpc
# @Public
# @RateLimit(30, 60)
vote! : {} => {}
vote! = |{}| {
    _ = Db.exec!("UPDATE votes SET n = n + 1", [])
    Live.publish!("votes", Lyn.null_val)
}

# @Init
start! : {} => {}
start! = |{}| Live.allow!("votes", "public")

# @Page("/")
Counter! : Val => Html
Counter! = |_props| {
    n = State.live!("n", "votes", votes!({}), "Counter.votes")
    <button onClick={|| vote!({})}>{n} votes</button>
}
```

```sql
-- database/migrations/001_votes.sql
CREATE TABLE votes (n INTEGER NOT NULL);
INSERT INTO votes VALUES (0);
-- down
DROP TABLE votes;
```

- `State.live!(name, channel, first, function)`: when something is published on the channel, the browser calls the function (`file.function`, with `# @Rpc`) and shows what it gives. The function decides what this visitor may see.
- `Live.publish!(channel, value)` tells all who listen.
- `Live.allow!` says who may listen: `"public"`, `"auth"`, `"role:staff"`, a permission, or `"owner"` for `"user:*"` and `"job:*"`. Without it nobody may.

The browser keeps a connection open for it (server-sent events), at most 128 of them at a time. Channels are inside one server process: with several, each knows its own visitors only.
