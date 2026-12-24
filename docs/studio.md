# Lyn Studio

`http://127.0.0.1:8080/_lyn/studio`, while developing. It looks the same in every Lyn port:

| | |
|---|---|
| Overview | what the app has, and its `.env` settings with the middle of secrets hidden |
| Routes & RPC | pages, addresses and server functions, and a place to call them |
| Components | [the component graph](#the-component-graph): props, what renders what, and who reads or writes each context |
| Auth & Middleware | act as another account; which guards stand before each address |
| Database | tables, a SQL runner, [migrations](database.md), the queue, the cache |
| UI & Generator | add a [ready-made component](ui-components.md) or one that others share, make a page for a table, save a component as a file for another app |
| Activity | [what the app does when nobody looks](#activity): live events, scheduled tasks, mail |
| Profiler | the last requests, with their queries |
| Diagnostics | what `lynroc check` finds, now, and in which files |

## Who can open it

Only a visitor at this computer, while the app isn't in production: the connection comes from this computer, the address in the browser is `localhost`, `*.localhost`, `127.0.0.1` or `[::1]`, nothing says that a proxy or tunnel is in between, and the request isn't from another site. Another name of this computer, such as one in `/etc/hosts`, is allowed in `.env`: `LYN_STUDIO_HOSTS=shop.test`. A refusal says what was wrong.

A tunnel that adds no headers, such as `ssh -R` or `ngrok tcp`, can't be told from a visitor here if it also keeps the name `localhost`. Don't lend an app that runs with `lynroc serve` to others: use `lynroc build` and production.

To use the Studio of another machine, bring its port to your own computer with `ssh -L 8080:127.0.0.1:8080 you@machine`.

What changes something also needs the header `X-Lyn-Studio: 1`, which only Studio's own page can send.

## Secrets

A setting whose name has `secret`, `pass`, `token`, `key`, `private`, `credential` or `auth` in it shows only its ends (`sk_l••••••••3f9a`; under 8 characters, nothing of it). **Unmask** shows the whole value and **Copy** copies it: only what the `.env` file sets, not what the environment does.

A column that is called a password, a token, a secret or an API key shows `[hidden]` instead of its value, in the tables and in the SQL runner. Messages of errors, also the Admin Console's, lose the user and password in addresses, what follows `password=`, and the values of the secret settings. The profiler hides passwords, tokens and cookies. The cache tab lists keys, never values.

## Activity

**Live Hub** shows the channels of `Live.allow!` and those that have events, how many pages follow each, and the last 50 events with their value. **Send** publishes one, as `Live.publish!` does. Events are in the memory of the server: after each change of a file the list starts empty.

**Schedules** shows every [`# @Schedule`](queue-and-schedule.md) function, when it runs next, and how its last run went. **Run now** runs one, due or not, in a process of its own: nobody is signed in and there is no request. It doesn't count as the run of this minute, and is refused while the function runs. After three seconds the page goes on, and the result is in the list later. An app with its database in memory can't use it.

**Sent Mail** shows the last mails that the app sent or failed to send, also those of `lynroc queue:work`.

For these pages the last 50 mails (24 hours, 8 MB, 256 KB of each text) and the last run of each task are kept in `.lyn-cache/studio`, which only you can read. None are kept in production, or when nobody has opened Studio for 24 hours.

## SQL

The SQL runner shows the first 200 rows it gets. It runs one `SELECT` that reads, for ten seconds at most. For anything else, switch on **Allow write queries**: that is stopped after ten seconds, too, and what its earlier statements did stays. The sessions stay out of reach.

## A page for a table

The generator writes a page with a table's rows, a form that adds one and **Delete** on each, into the pages folder. `Category` finds the table `category` or `categories`, whatever its case, and leaves it as it is. When there is none, it also writes a migration that makes `categories`: run it in the Migrations tab. Columns with a secret or a right in them (`password_hash`, `role`) are left out: write that part yourself, with a check of who may change it. The page is your own file then.

## Components of others

**Online Explorer** lists the components of a GitHub repository, shows their code and their demo, and copies one into `ui/components`. Both are Roc of somebody else that runs on your computer, so read the code first.

A demo runs in a process of its own, without the settings of your app. While it is compiled, the compiler reads only the demo's folder, the system's folders and its own. After that the demo can only draw its page: it opens no connection, starts no program, writes no file, and reads none but its own folder and the system's libraries. It is stopped after ten seconds. Its page is shown in a frame with an origin of its own.

macOS does this with its sandbox, Linux with Landlock (5.13 and later) and a filter of system calls. Where that isn't there, Studio doesn't run demos and says so. This is a layer, not a virtual machine: a component that you install is a part of your app, and may do what your app may.

## The component graph

The Components tab draws every component of the app as a box: pages (with their address), the layout and components, in columns from the pages to what they render.

- **Renders**: an arrow from a component to each component tag in its markup, labelled with what the tag gives it. The dashed arrows of the layout go to the pages it is around; a page with `# @NoLayout` has none.
- **Props**: what a component reads from its props, such as `props.get("title")`.
- **Contexts**: values that components share with `State.context!`, as round boxes. An orange arrow goes from each component that writes a context, a dotted one to each component that only reads it.
- Click a box for its props, what it renders, who renders it, the layout around it, and its contexts. Components that nothing renders, and markup that can't be read, are listed when nothing is selected.

## Where an error happened

While developing, the page of an error, the answer of a function and the terminal name the file and the line of the statement: `ui/pages/index.lynroc:12`. In production, and for every visitor who isn't at this computer, there is only "Something went wrong on the server"; the terminal has the rest. When a function that was called has returned, and the rest of the same statement fails, the line is the last one of that function.
