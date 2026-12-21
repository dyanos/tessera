# std.mail

[Standard library](README.md) · [Source](../../lib/std/mail.csec)

Named FIFO mailboxes connect threads, microthreads and OS processes in the same
user session. Messages are copied into a queue of about 1 MiB per mailbox.
A receive removes one message. Read its metadata on the same endpoint before
receiving again. Waiting is cooperative for microthreads.

Use a dedicated mailbox name for the example. Close each endpoint after use.
On POSIX named storage can persist after close. See [sharedRemove](std.shared.md#regions-and-locks)
for the effect of unlinking a name. The `csec_mail_*` declarations bind the runtime.

```tessera
import std.mail

def main(): Int {
    val inbox = mailReceiver("tess_docs_demo_orders");
    val sender = mailSender("tess_docs_demo_orders", "shop");
    if (mailSendTagged(sender, 7, "tea")) {
        println(mailReceiveTimeout(inbox, 100, "empty"));
        println(mailLastSender(inbox));
    }
    mailClose(sender);
    return mailClose(inbox);
}
```

## Endpoints

| Signature | Behavior |
| --- | --- |
| `mailSender(mailbox: String, senderName: String): Long` | Opens an endpoint with a caller-supplied sender label. Returns 0 on failure. |
| `mailReceiver(mailbox: String): Long` | Opens an endpoint for receiving. Returns 0 on failure. |
| `mailClose(endpoint: Long): Int` | Releases one endpoint and returns 0. |

## Delivery

| Signature | Behavior |
| --- | --- |
| `mailSend(sender: Long, body: String): Boolean` | Queues a string with tag 0. Returns false if full, oversized or invalid. |
| `mailSendTagged(sender: Long, tag: Long, body: String): Boolean` | Queues a string with the supplied tag and reports success. |
| `mailReceive(receiver: Long): String` | Waits for the next message and returns its body. |
| `mailReceiveTimeout(receiver: Long, milliseconds: Int, fallback: String): String` | Returns the next body or the fallback when the wait expires. |
| `mailPoll(receiver: Long): Boolean` | Takes one message without waiting. On success read the body with mailLastBody. |
| `mailCount(endpoint: Long): Int` | Counts messages currently queued. |
| `mailHasMail(endpoint: Long): Boolean` | Tests whether the queue currently contains any messages. Another reader can take them before the next call. |

## Most recently received message

| Signature | Behavior |
| --- | --- |
| `mailLastBody(receiver: Long): String` | Returns the body of the last message taken through this endpoint. |
| `mailLastSender(receiver: Long): String` | Returns its sender label. |
| `mailLastTag(receiver: Long): Long` | Returns its integer tag. |
