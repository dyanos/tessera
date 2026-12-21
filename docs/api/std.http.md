# std.http

[Standard library](README.md) · [Source](../../lib/std/http.csec)

Build HTTP and HTTPS requests, read response bodies and consume Server-Sent Events. Use [std.json](std.json.md) for JSON values. Windows uses WinHTTP. Linux and macOS load libcurl at runtime.

This example expects a local service on port 8080. A transport failure can produce status zero. Check the HTTP status separately from the transport error.

```tessera
import std.http

def main(): Int {
    val request = httpRequest("GET", "http://127.0.0.1:8080/status");
    val response = request.timeout(5000).send();
    request.free();
    println(response.status());
    if (response.ok()) { println(response.text()); }
    else { println(response.error()); }
    response.close();
    return 0;
}
```

## Functions

| Signature | Behavior |
| --- | --- |
| `httpStatusOk(status: Int): Boolean` | Test for an HTTP status from 200 through 299. |
| `httpRequest(method: String, url: String): HttpRequest` | Create a reusable request with an explicit HTTP method. |
| `httpGet(url: String): HttpResponse` | Send a GET. Close the returned response. |
| `httpPost(url: String, contentType: String, body: String): HttpResponse` | POST text using the specified media type. |
| `httpPostJson(url: String, json: String): HttpResponse` | POST JSON text as `application/json`. |
| `fetchText(url: String): String` | GET the body as text. Returns an empty string on failure or non-2xx status. |
| `fetchJson(url: String): Json` | GET and parse a document. Check `isValid()` and free the document. |
| `fetchPageText(url: String): String` | Fetch page text, converting HTML to readable text. |
| `download(url: String, path: String): Long` | Save a URL to disk. Returns bytes written or `-1`. |
| `urlEncode(text: String): String` | Percent-encode a query value or path segment. |
| `urlDecode(text: String): String` | Decode percent escapes and replace plus signs with spaces. |
| `urlResolve(base: String, link: String): String` | Resolve a relative or absolute link against a page URL. |
| `htmlToText(html: String): String` | Extract visible text, decode entities and separate blocks. |
| `htmlTitle(html: String): String` | Extract the title or return an empty string. |
| `htmlLinks(html: String, base: String): String` | Return unique absolute HTTP(S) link targets, one per line. |
| `httpLastError(): String` | Read the runtime’s last HTTP error. |
| `urlHost(url: String): String` | Extract the lowercase host including any explicit port. Returns an empty string without a scheme. |
| `sameHost(a: String, b: String): Boolean` | Compare extracted host strings, including ports. Two missing hosts also compare equal. |

## HttpResponse

| Signature | Behavior |
| --- | --- |
| `status(): Int` | HTTP status code or zero if no response arrived. |
| `ok(): Boolean` | Test for a 2xx status. |
| `error(): String` | Transport error message or an empty string. |
| `header(name: String): String` | Look up a case-insensitive header. Missing headers give an empty string. |
| `headers(): String` | Return all headers as lines. |
| `contentType(): String` | Read the Content-Type header. |
| `text(): String` | Wait for completion and read remaining text after any incremental reads. |
| `json(): Json` | Parse remaining text as a new JSON document. Check validity and free separately. |
| `size(): Long` | Report body size in bytes. |
| `saveTo(path: String): Long` | Write the body to a file without text conversion. Returns bytes written or `-1`. |
| `received(): Long` | Read transfer progress in bytes. |
| `isDone(): Boolean` | Check whether the transfer has finished. |
| `nextLine(): Boolean` | Wait for the next line. Returns false at end of input. |
| `line(): String` | Read the current line without its terminator. |
| `nextEvent(): Boolean` | Wait for the next server-sent event. Returns false at end of stream. |
| `eventData(): String` | Read the current event payload. |
| `eventName(): String` | Read the current event name. |
| `eventId(): String` | Read the event ID. |
| `close(): Int` | Release the response and abandon any unfinished transfer. Returns zero. |

## HttpRequest

| Signature | Behavior |
| --- | --- |
| `header(name: String, value: String): HttpRequest` | Set a request header and return the request. |
| `bearer(token: String): HttpRequest` | Add bearer authorization unless the token is empty. |
| `body(text: String): HttpRequest` | Set a text body. |
| `body(contentType: String, text: String): HttpRequest` | Set both the media type and body. |
| `json(text: String): HttpRequest` | Set a JSON text body and its media type. |
| `json(doc: Json): HttpRequest` | Serialize a document as the JSON body. |
| `timeout(milliseconds: Long): HttpRequest` | Set the timeout in milliseconds. The default is 120000. Zero selects the system default. |
| `send(): HttpResponse` | Wait for the entire response. The request remains reusable. |
| `open(): HttpResponse` | Return once headers arrive. Use `nextLine()` or `nextEvent()` for incremental reads. |
| `free(): Int` | Release the request and return zero. Close each response separately. |

## Streaming

Use `request.open()` to obtain a response. Loop while `response.nextEvent()` succeeds and read `response.eventData()` inside the loop. For line-oriented protocols, pair `nextLine()` with `line()`. Close the response even if the loop exits early. For binary downloads use `saveTo` or `download`.
