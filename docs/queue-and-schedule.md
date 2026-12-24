# Jobs and times

```roc
# ui/pages/reports.lynroc
# @Job("report")
make_report! : Val => Val
make_report! = |payload| {
    Queue.progress!(50, "counting")
    Lyn.obj([("text", Lyn.str("Report for ${Lyn.get_str(payload, "month", "?")}"))])
}

# @Rpc
# @Public
order! : Str => I64
order! = |month| Queue.push!("report", Lyn.obj([("month", Lyn.str(month))]))

# @Rpc
# @Public
state_of! : I64 => Val
state_of! = |id| Queue.get!(id).get("status")

# @Schedule("30 8 * * 1-5")
every_morning! : {} => {}
every_morning! = |{}| {
    Lyn.log!("good morning")
}

# @Page("/")
Reports! : Val => Html
Reports! = |_props| {
    id = State.use!("id", 0)
    <button onClick={|| { $id = order!("May") }}>Order {id}</button>
}
```

- `Queue.push!(name, payload)` puts a job into the database and gives its number. It is done after the request, by the server itself or by `lynroc queue:work`.
- A job that fails is tried again, three times in all. It can run twice if the server stops in the middle: write it so that this does no harm.
- `Queue.get!(id)` has `status` (`pending`, `running`, `completed`, `dead`), `progress` and `result`. `Queue.push_for!(name, payload, account)` is for one account, so that only it may follow the job with [live](live.md).
- `# @Schedule("30 8 * * 1-5")`: minute, hour, day, month, day of the week, in the time zone of the server. Here: half past eight, Monday to Friday.
- A function that ends the server's process (a recursion without an end, say) isn't run again in the same minute, and the next process [waits a little](limits.md#the-server) before it runs jobs and scheduled functions.
- `LYN_JOBS=off` switches both off in the server, for when `lynroc queue:work` runs apart. In a built app that is `./app queue:work`.

`lynroc queue:stats` counts the jobs, `lynroc schedule:list` shows the times. Jobs need a database in a file.
