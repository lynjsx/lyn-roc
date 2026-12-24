import Host
import Val

Auth := [].{
    ask! : Str, List(Val) => Val
    ask! = |what, args| Val.from_host(Host.call!(what, Val.to_json(List(args))))

    ## Who is signed in: a map, or null.
    user! : {} => Val
    user! = |{}| Auth.ask!("auth.user", [])

    ## Signs this visitor in. The session gets a new id.
    login! : Val => {}
    login! = |user| {
        _ = Auth.ask!("auth.login", [user])
        {}
    }

    logout! : {} => {}
    logout! = |{}| {
        _ = Auth.ask!("auth.logout", [])
        {}
    }

    ## Ends every session of an account, on all computers.
    end_sessions! : Val => {}
    end_sessions! = |user_id| {
        _ = Auth.ask!("auth.end_sessions", [Str(user_id.to_str())])
        {}
    }

    is_allowed! : Str => Bool
    is_allowed! = |permission| Auth.ask!("auth.is_allowed", [Str(permission)]).truthy()

    ## Ends the request with 401 or 403 when the visitor may not do this.
    require_perm! : Str => {}
    require_perm! = |permission| {
        _ = Auth.ask!("auth.require_perm", [Str(permission)])
        {}
    }

    ## What gives a role its permissions: `Auth.grant!("staff", ["orders.*"])`. Call it in a function with `# @Init`.
    grant! : Str, List(Str) => {}
    grant! = |role, permissions| {
        _ = Auth.ask!("auth.grant", [Str(role), List(permissions.map(|p| Str(p)))])
        {}
    }

    ## The hash of a password, for the database.
    hash_password! : Str => Str
    hash_password! = |password| Auth.ask!("auth.hash", [Str(password)]).to_str()

    ## Give null for the hash when there is no such account: it takes as long as with one.
    verify_password! : Str, Val => Bool
    verify_password! = |password, hash| Auth.ask!("auth.verify", [Str(password), hash]).truthy()

    ## Small things about this visitor, also without an account.
    session_get! : Str => Val
    session_get! = |key| Auth.ask!("session.get", [Str(key)])

    session_set! : Str, Val => {}
    session_set! = |key, v| {
        _ = Auth.ask!("session.set", [Str(key), v])
        {}
    }

    session_del! : Str => {}
    session_del! = |key| {
        _ = Auth.ask!("session.del", [Str(key)])
        {}
    }

    ## Is this a visitor at the computer the development server runs on? Never on a live site.
    is_dev! : {} => Bool
    is_dev! = |{}| Auth.ask!("auth.is_dev", []).truthy()

    ## A signed token (HS256) that is good for so many seconds.
    jwt_sign! : Val, I64 => Str
    jwt_sign! = |claims, seconds| Auth.ask!("jwt.sign", [claims, Int(seconds)]).to_str()

    ## What is in a token; null when it is wrong or too old.
    jwt_verify! : Str => Val
    jwt_verify! = |token| Auth.ask!("jwt.verify", [Str(token)])
}
