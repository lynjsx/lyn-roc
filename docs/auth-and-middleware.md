# Signing in and permissions

Lyn has sessions, hashes for passwords, roles and permissions. The table of accounts and the page to sign in are yours.

```json
{ "name": "my-app", "database": "database/app.sqlite", "auth": { "table": "users" } }
```

With `"auth"` in `lyn.json` the account is read from its table again with each request: a role that was taken away is gone at once, a new password or a deleted account ends the sessions. The table needs a column `id`; `role` is used by the guards, `password_hash` never leaves the server with the account.

```sql
-- database/migrations/001_users.sql
CREATE TABLE users (id INTEGER PRIMARY KEY, email TEXT NOT NULL UNIQUE, name TEXT NOT NULL, role TEXT NOT NULL DEFAULT 'member', password_hash TEXT NOT NULL);
CREATE TABLE posts (id INTEGER PRIMARY KEY, user_id INTEGER NOT NULL, title TEXT NOT NULL);
-- down
DROP TABLE posts;
DROP TABLE users;
```

```roc
# ui/Accounts.lynroc
# @Rpc
# @Public
# @RateLimit(10, 60)
sign_in! : Str, Str => Bool
sign_in! = |email, password| {
    user = Db.one!("SELECT * FROM users WHERE email = ?", [Lyn.str(email.trim().with_ascii_lowercased())])
    if !Auth.verify_password!(password, user.get("password_hash")) { return Lyn.throw!(422, "Wrong address or password.") }
    Auth.login!(user)
    True
}

# @Rpc
# @Auth
sign_out! : {} => {}
sign_out! = |{}| Auth.logout!({})

# @Rpc
# @Auth
delete_post! : I64 => Bool
delete_post! = |id| {
    # whose post is it?
    Db.exec!("DELETE FROM posts WHERE id = ? AND user_id = ?", [Lyn.int(id), Auth.user!({}).get("id")]) == 1
}

# @Rpc
# @Permission("posts.delete", label="Delete posts of others", group="Posts")
delete_any! : I64 => Bool
delete_any! = |id| Db.exec!("DELETE FROM posts WHERE id = ?", [Lyn.int(id)]) == 1

# @Init
start! : {} => {}
start! = |{}| {
    Auth.grant!("editor", ["posts.*"])
    Auth.grant!("admin", ["*"])
}
```

```roc
# ui/pages/login.lynroc
# @Page("/login")
Login! : Val => Html
Login! = |_props| {
    email = State.use!("email", "")
    password = State.use!("password", "")
    <form onSubmit={|e| { e.preventDefault(); _ = Accounts.sign_in!(email, password); navigate("/account", { reload: True }) }}>
        <input type="email" value={email} onInput={|e| { $email = e.target.value }} />
        <input type="password" value={password} onInput={|e| { $password = e.target.value }} />
        <button>Sign in</button>
    </form>
}

# @Page("/account")
# @Auth
Account! : Val => Html
Account! = |_props| {
    user = Auth.user!({})
    <main>
        <h1>{user.get("name")}</h1>
        {if Auth.is_allowed!("posts.delete") { <p>You may delete any post.</p> } else { "" }}
        <button onClick={|| { Accounts.sign_out!({}); navigate("/", { reload: True }) }}>Sign out</button>
    </main>
}
```

- `Auth.verify_password!` takes as long for an account that doesn't exist: give it null, as above. `Auth.hash_password!("...")` makes the hash (PBKDF2, 600,000 rounds).
- A visitor who isn't signed in is sent from a guarded page to `/login`, if the app has that page.
- `Auth.user!({})` is null for a guest.

## Guards

| | on |
|---|---|
| `# @Auth` | pages, `@Rpc`, `@Route` |
| `# @Auth("admin", "staff")` | the same: one of these roles, spelled exactly like this. An admin isn't staff by himself |
| `# @Permission("posts.delete")` | the same. `label` and `group` are for Lyn Admin |
| `# @RateLimit(10, 60)` | the same: 10 in 60 seconds for one address |

Several lines must all be fulfilled. A guard that wouldn't be asked, such as on a part of a page or on a layout, is an error, and so is one with a spelling mistake.

In markup, a tag with a permission is there for those who have it, and left out for the others, on the server and after every change in the browser:

```roc
# ui/components/tools.lynroc
Tools! : Val => Html
Tools! = |props| <p>
    <a href="/posts">{props.get("title")}</a>
    <button permission="posts.delete">Delete</button>
    <a permission="posts.edit|posts.delete" href="/drafts">Drafts</a>
</p>
```

That hides a button and protects nothing: the function that it calls needs its own `# @Permission`.

In the code: `Auth.is_allowed!("posts.delete")` answers, `Auth.require_perm!("posts.delete")` ends the request with 401 or 403.

`Auth.grant!` gives a role its permissions, in a function with `# @Init`, which runs when the app starts. A line that you take out of the code is gone with the next start. [Lyn Admin](admin.md) can give more: roles and groups that are kept in the database.

There is no other middleware: what several functions have to check, they call.

## The session

```roc
# ui/Visits.lynroc
# @Rpc
# @Public
visit! : {} => I64
visit! = |{}| {
    n = Auth.session_get!("visits").to_i64(0) + 1
    Auth.session_set!("visits", Lyn.int(n))
    n
}
```

This works without an account too. A session ends after 12 hours without a visit, and after 7 days in any case. The cookie holds a random number only, is `HttpOnly` and `SameSite=Lax`, and behind HTTPS `Secure`. `Auth.end_sessions!(id)` ends all sessions of an account.

## Tokens

`Auth.jwt_sign!(claims, seconds)` gives a signed text (JWT, HS256, with the key `APP_KEY`), `Auth.jwt_verify!(token)` its claims, or null when it is wrong or too old. Signing in with other services (OAuth) isn't there: see [limits](limits.md).
