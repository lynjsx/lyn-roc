# While you write

`lynroc serve` looks at your files and brings a change to the open pages:

- A change of the page is put into it, and the state of its components stays.
- A change of the server's code makes a new library of the app, which a new process loads. That takes a second or two. Requests wait for it.
- With a mistake, the page shows it with its file and line, and goes on when it is mended.
- A change of `lyn.json` or `.env` starts the app again.

In production, and in a built app, nothing of this is there.

A session stays when the app starts again, if `database` names a file. State in the browser is gone after a reload of the page.
