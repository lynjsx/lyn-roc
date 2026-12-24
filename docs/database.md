# Database

SQLite, in the file that `lyn.json` names: `"database": "database/app.sqlite"`. Without it the app has a database in memory, which is empty after each start.

```sql
-- database/migrations/001_accounts.sql
CREATE TABLE accounts (id INTEGER PRIMARY KEY, name TEXT NOT NULL, cents INTEGER NOT NULL CHECK (cents >= 0));
INSERT INTO accounts (name, cents) VALUES ('Ada', 5000), ('Grace', 100);
-- down
DROP TABLE accounts;
```

`lynroc migrate` runs the files in `database/migrations/` that haven't run yet, in the order of their names. `lynroc migrate:rollback` undoes those of the last time with the part under `-- down`, and `lynroc migrate:status` says which have run. `lynroc make:migration add_color` makes a new file: its name begins with the time in UTC and is always later than those that are there. `serve` doesn't migrate by itself; it says when some wait. `migrate` doesn't run the functions with `# @Init`, so those may read tables that a migration makes.

```roc
# ui/pages/index.lynroc
all! : {} => Val
all! = |{}| Db.query!("SELECT id, name, cents FROM accounts ORDER BY id", [])

# @Rpc
# @Public
send! : I64, I64, I64 => Val
send! = |from, to, cents| {
    if cents <= 0 { return Lyn.throw!(422, "An amount above zero, please.") }
    moved = Db.transaction!(|{}| {
        taken = Db.exec!("UPDATE accounts SET cents = cents - ? WHERE id = ? AND cents >= ?", [Lyn.int(cents), Lyn.int(from), Lyn.int(cents)])
        given = Db.exec!("UPDATE accounts SET cents = cents + ? WHERE id = ?", [Lyn.int(cents), Lyn.int(to)])
        if taken == 1 and given == 1 { Ok({}) } else { Err(NotMoved) }
    })
    match moved {
        Ok(_) => all!({})
        Err(NotMoved) => Lyn.throw!(422, "That didn't work.")
    }
}

# @Page("/")
Index! : Val => Html
Index! = |_props| {
    accounts = State.use!("accounts", all!({}))
    <main>
        <ul>{accounts.map(|a| <li>{a.get("name")}: {Lyn.format_money(a.get("cents").to_i64(0))}</li>)}</ul>
        <button onClick={|| { $accounts = send!(1, 2, 1000) }}>10.00 from Ada to Grace</button>
    </main>
}
```

| | |
|---|---|
| `Db.query!(sql, values)` | all rows, a list of maps |
| `Db.one!(sql, values)` | the first row, or null |
| `Db.scalar!(sql, values)` | the first column of the first row, or null |
| `Db.exec!(sql, values)` | how many rows were changed |
| `Db.insert!(sql, values)` | the id of the new row |
| `Db.try_exec!(sql, values)` | the same as `Db.exec!` in a `Try`: `Err(SqlErr(text))` when SQLite refuses it, such as a name that is there already |
| `Db.transaction!(work!)` | all or nothing: with `Err`, or an error in the request, nothing stays |

The values are a `List(Val)`, one for each `?`: `[Lyn.int(3), Lyn.str("tea")]`. **Never put a value into the text of the statement**, not even one that you have checked. A wrong number of values, or a second statement behind a `;`, is an error.

A mistake in SQL ends the request with a 500; the log has SQLite's words. Numbers, texts and null come back as they were stored. True and False are stored as 1 and 0.
