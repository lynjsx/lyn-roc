## The one door to the server, which is written in C (src/lyn_roc.c): the name of what is wanted and its
## arguments as JSON; the answer is JSON. Apps use the modules around it: Db, Auth, Http and so on.
Host := [].{
    call! : Str, Str => Str
}
