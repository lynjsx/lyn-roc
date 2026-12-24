# Lyn Admin

`/_lyn/admin` is for those who run the app, in production too: lists and forms made from your functions, exports of tables, roles and groups.

```roc
# ui/Orders.lynroc
# @Admin(title="Orders", type="table", group="Shop")
# @Permission("orders.see")
orders! : {} => Val
orders! = |{}| Db.query!("SELECT id, name, paid FROM orders ORDER BY id", [])

# @Admin(title="Mark as paid", type="form", group="Shop", confirm="Is it paid?")
# @Permission("orders.pay")
mark_paid! : I64 => Str
mark_paid! = |id| {
    if Db.exec!("UPDATE orders SET paid = 1 WHERE id = ?", [Lyn.int(id)]) == 1 { "Done" } else { "There is no such order" }
}
```

```roc
# ui/Start.lynroc
# @Init
start! : {} => {}
start! = |{}| Auth.grant!("staff", ["admin.access", "orders.*"])
```

```sql
-- database/migrations/001_orders.sql
CREATE TABLE orders (id INTEGER PRIMARY KEY, name TEXT NOT NULL, paid INTEGER NOT NULL DEFAULT 0);
INSERT INTO orders (name) VALUES ('Mug');
-- down
DROP TABLE orders;
```

`type` is `table`, `stats`, `chart`, `log`, `detail`, `form`, `import`, `action` or `custom`; without it Lyn takes the one that fits the name and the parameters. A function with parameters gets a field for each, and `fields='{"role": {"options": ["member", "admin"]}}'` says more about them. `confirm` asks first, `danger` makes the button red. A function with `# @Admin` and without `# @Rpc` or `# @Route` can be called by the console only.

The console has its own guide with every setting and an example for each type: **Docs** at the top.

Functions with an address below `/api/admin`, with a name that starts with `admin_`, or with `# @Auth("admin")` are there without `# @Admin`. `"admin": {"autoDiscover": false}` in `lyn.json` ends that, and `# @Admin(hidden=true)` hides one.

## Who gets in

- an account with the role `admin`, `super`, `superadmin`, `super_admin` or `owner`, or with the permission `admin.access`
- who knows `LYN_ADMIN_PASSWORD`, or the password whose hash is in `LYN_ADMIN_PASSWORD_HASH` (made by `Auth.hash_password!`); the name is `LYN_ADMIN_EMAIL`, `LYN_ADMIN_USER`, or `admin`. While one of them is set, only this account signs in here
- a program that sends `LYN_ADMIN_TOKEN` (32 characters or more) as `X-Lyn-Admin-Token`
- while developing, for an app without accounts: whoever can open [Studio](studio.md#who-can-open-it)

Ten tries a minute. `LYN_ADMIN_HOSTS` names the hosts the console answers to. When the accounts can't be read, because the database is broken or locked, the console is closed to everybody and says so.

The quick sign-in without a password is there while developing only, at this computer, for accounts with one of the roles above.

A `# @Permission` or `# @Auth` of a function is asked here too.

## Roles and groups

Permissions come from the code (`# @Permission`, `Auth.grant!`) and from here: roles that you make, groups of accounts with roles. What is given here is in the database and stays. Hashes of passwords and tokens are neither shown nor exported.
