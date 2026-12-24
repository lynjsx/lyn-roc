# Testing an app

`lynroc check` compiles the whole app and is a good first test: types, markup, guards and the browser's part are all looked at. It gives 1 when something is wrong.

There is no library for tests of an app. What works well is to start the server and ask it, with any tool:

```bash
lynroc check my-app
lynroc serve my-app --port 8099 &
server=$!
sleep 10
curl -fsS http://127.0.0.1:8099/ | grep "It works"
curl -fsS http://127.0.0.1:8099/_lyn/rpc -H 'X-Lyn-Rpc: 1' -H 'Content-Type: application/json' \
  -d '{"fn":"Tickets.order_tickets","args":[3]}'
kill $server
```

A function for the browser has the name `File.function` there, without the `!`. The answer is `{"ok":true,"result":...}`, or `{"ok":false,"error":"..."}`.

For pages with state, [jsdom](https://github.com/jsdom/jsdom) is enough for most things: `tests/lib.mjs` in this repository opens a page of the server in it, clicks and types.

`expect` at the left edge of a file isn't run by `lynroc check`. An `expect` in a function that turns out to be false, and a `crash`, end the request with a 500.
