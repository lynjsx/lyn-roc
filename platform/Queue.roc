import Host
import Val

## Work for later, done by the function with `# @Job("...")`.
Queue := [].{
    ask! : Str, List(Val) => Val
    ask! = |what, args| Val.from_host(Host.call!(what, Val.to_json(List(args))))

    ## The number of the job.
    push! : Str, Val => I64
    push! = |job, payload| Queue.ask!("queue.push", [Str(job), payload]).to_i64(0)

    ## The same for one account, so that only it may see how far the job is.
    push_for! : Str, Val, Val => I64
    push_for! = |job, payload, user_id| Queue.ask!("queue.push", [Str(job), payload, Str(user_id.to_str())]).to_i64(0)

    get! : I64 => Val
    get! = |id| Queue.ask!("queue.get", [Int(id)])

    ## In a job: how far it is, 0 to 100.
    progress! : I64, Str => {}
    progress! = |percent, message| {
        _ = Queue.ask!("queue.progress", [Int(percent), Str(message)])
        {}
    }
}
