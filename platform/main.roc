platform ""
    requires {} { dispatch! : Str, Str, Str, Str => Str }
    exposes [Lyn, Val, Html, Lx, State, Db, Auth, Http, Live, Cache, Queue, Mail, Storage, LynCrypto, Env]
    packages {}
    provides { "roc_dispatch": dispatch_for_host! }
    hosted { "lyn_host_call": Host.call! }
    targets: {
        inputs_dir: "targets/",
        arm64mac: { inputs: ["bridge.o", app], output: Shared },
        x64mac: { inputs: ["bridge.o", app], output: Shared },
        x64glibc: { inputs: ["bridge.o", app], output: Shared },
        arm64glibc: { inputs: ["bridge.o", app], output: Shared },
    }

import Host
import Lyn
import Val
import Html
import Lx
import State
import Db
import Auth
import Http
import Live
import Cache
import Queue
import Mail
import Storage
import LynCrypto
import Env

## kind: "comp", "fn", "endpoint", "job" or "init"
dispatch_for_host! : Str, Str, Str, Str => Str
dispatch_for_host! = |kind, name, args, extra| dispatch!(kind, name, args, extra)
