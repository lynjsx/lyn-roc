# Mail

```roc
# ui/pages/contact.lynroc
# @Rpc
# @Public
# @RateLimit(3, 600)
contact! : Str, Str => Bool
contact! = |from, text| {
    if text.trim().is_empty() { return Lyn.throw!(422, "Write something first.") }
    Mail.send!("shop@example.com", "Question from ${from.trim()}", text)
}

# @Page("/")
Contact! : Val => Html
Contact! = |_props| {
    text = State.use!("text", "")
    sent = State.use!("sent", False)
    <form onSubmit={|e| { e.preventDefault(); $sent = contact!("the website", text) }}>
        <textarea value={text} onInput={|e| { $text = e.target.value }} />
        <button>Send</button>
        {if sent.truthy() { <p>Thank you.</p> } else { "" }}
    </form>
}
```

`Mail.send!(to, subject, text)` gives `False` when the mail couldn't be handed over, or when a line break is in the address or subject.

| `MAIL_DRIVER` | |
|---|---|
| `log` | written into `.lyn-cache/mail.log`. This is what happens while developing |
| `smtp` | to the mail server `SMTP_HOST` and `SMTP_PORT`, from `MAIL_FROM` |
| `none` | nowhere |

**The connection to the mail server isn't encrypted, and Lyn doesn't sign in there.** Use a mail server on the same computer, such as Postfix, that hands the mails on. HTML and attachments aren't there either.

A mail takes time. Send it from a [job](queue-and-schedule.md), so that the visitor doesn't wait.
