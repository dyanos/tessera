# std.openai

[Standard library](README.md) · [Source](../../lib/std/openai.csec)

Client for servers implementing Chat Completions. The table describes fields sent by this library. Model and parameter support depends on the configured server. The following example builds and inspects a request locally.

```tessera
import std.openai

def main(): Int {
    val chat = newChat().user("Hello");
    println(chat.toString());
    chat.free();
    return 0;
}
```

## Functions

| Signature | Behavior |
| --- | --- |
| `envOr(name: String, fallback: String): String` | Read an environment variable, using the fallback for missing or empty values. |
| `openaiTrimSlash(url: String): String` | Remove one trailing slash from a base URL. |
| `newChat(): Chat` | Create an empty conversation. |
| `openaiErrorText(doc: Long): String` | Read `error.message` or `error` from a runtime JSON handle. |
| `openaiResult(response: HttpResponse): Json` | Build a JSON result with `_status` and any error. The caller still closes the response. |
| `openai(baseUrl: String, apiKey: String, model: String): OpenAI` | Create a client for a base URL including its API prefix. An empty key omits bearer authentication. |
| `openaiFromEnv(): OpenAI` | Read `OPENAI_BASE_URL`, `OPENAI_API_KEY` and `OPENAI_MODEL`. See the source for fallback values. |

## Chat

| Signature | Behavior |
| --- | --- |
| `message(role: String, content: String): Chat` | Append a role and text message. |
| `system(content: String): Chat` | Append system instructions. |
| `user(content: String): Chat` | Append a user message. |
| `assistant(content: String): Chat` | Append an assistant message. |
| `assistant(result: ChatResult): Chat` | Append the first assistant response including tool calls. |
| `toolResult(callId: String, content: String): Chat` | Append tool output associated with a call ID. |
| `tool(name: String, description: String, parameters: String): Chat` | Declare a function with a JSON Schema string describing its parameters. |
| `model(name: String): Chat` | Override the client model for this conversation. |
| `temperature(value: Double): Chat` | Set the temperature field. |
| `topP(value: Double): Chat` | Set the top_p field. |
| `maxTokens(count: Long): Chat` | Set max_tokens. |
| `seed(value: Long): Chat` | Set the sampling seed. |
| `stop(text: String): Chat` | Append a stop sequence. |
| `jsonMode(): Chat` | Request a JSON object via response_format. |
| `option(path: String, json: String): Chat` | Set another request field using a JSON path and serialized JSON value. |
| `messageCount(): Long` | Count messages in the conversation. |
| `json(): Json` | Access the same document through a Json wrapper. |
| `toString(): String` | Serialize the current request body. |
| `free(): Int` | Release the shared conversation document once. |

## ChatResult

| Signature | Behavior |
| --- | --- |
| `ok(): Boolean` | Check that the first choice exists. |
| `status(): Long` | Read the HTTP status or zero for transport failure. |
| `error(): String` | Read an error message or an empty string. |
| `text(): String` | Read the first reply. |
| `text(choice: Long): String` | Read a reply by zero-based choice index. |
| `reasoning(): String` | Read the first choice’s reasoning_content field when supplied. |
| `finishReason(): String` | Read the first choice’s finish_reason. |
| `choiceCount(): Long` | Count choices. |
| `model(): String` | Read the model reported by the server. |
| `id(): String` | Read the completion ID. |
| `promptTokens(): Long` | Read usage.prompt_tokens or zero. |
| `completionTokens(): Long` | Read usage.completion_tokens or zero. |
| `totalTokens(): Long` | Read usage.total_tokens or zero. |
| `toolCallCount(): Long` | Count tool calls on the first message. |
| `toolCallId(index: Long): String` | Read the call ID at the given index. |
| `toolCallName(index: Long): String` | Read the requested function name. |
| `toolCallArguments(index: Long): String` | Read the raw JSON arguments string. |
| `toolCallArgs(index: Long): Json` | Parse the arguments into a new Json document. Check validity and free separately. |
| `json(): Json` | Access the same response document. |
| `toString(): String` | Serialize the response with indentation. |
| `free(): Int` | Release the result document once. |

## ChatStream

| Signature | Behavior |
| --- | --- |
| `next(): Boolean` | Wait for another content fragment. Returns false on completion, end of input or failure. |
| `delta(): String` | Read the latest fragment. |
| `text(): String` | Read all text received so far. |
| `finishReason(): String` | Read the reported stopping reason. |
| `totalTokens(): Long` | Read reported total usage, defaulting to zero. |
| `status(): Int` | Read the HTTP status. |
| `ok(): Boolean` | Check for a 2xx status. |
| `error(): String` | Read the stream error message. |
| `close(): Int` | Close the response and release stream state. |

## OpenAI

| Signature | Behavior |
| --- | --- |
| `baseUrl(): String` | Read the configured base URL. |
| `defaultModel(): String` | Read the client’s default model. |
| `withModel(name: String): OpenAI` | Change the default model and return the client. |
| `withTimeout(milliseconds: Long): OpenAI` | Set the timeout in milliseconds. Default 120000. |
| `header(name: String, value: String): OpenAI` | Add a header to subsequent requests. |
| `request(method: String, path: String): HttpRequest` | Build an authenticated HttpRequest for a path beginning with a slash. Free after use. |
| `postJson(path: String, body: String): Json` | POST serialized JSON and return the parsed response with `_status`. |
| `getJson(path: String): Json` | GET a path and return its JSON result with `_status`. |
| `complete(chat: Chat): ChatResult` | POST to `/chat/completions`. Check the returned result before reading choices. |
| `stream(chat: Chat): ChatStream` | Open a streaming completion. Close it after reading. |
| `ask(prompt: String): String` | Send a single user message. Failure yields an empty string. |
| `ask(system: String, prompt: String): String` | Send system instructions and one user message. |
| `embeddings(input: String): Json` | Request embeddings using the default model. |
| `embeddings(model: String, input: String): Json` | Request embeddings using the specified model. Read `data[0].embedding` from the result. |
| `models(): Json` | GET `/models`. Model IDs are at `data[i].id`. |
| `free(): Int` | Release client configuration once. |

## Sending a conversation

With the environment configured, this example sends a request to the configured service. It may incur charges.

```tessera
import std.openai

def main(): Int {
    val client = openaiFromEnv();
    val chat = newChat().user("Hello");
    val result = client.complete(chat);
    if (result.ok()) { println(result.text()); }
    else { println(result.error()); }
    result.free();
    chat.free();
    client.free();
    return 0;
}
```

For streaming, call `client.stream(chat)`, print `delta()` while `next()` succeeds, inspect `error()` and call `close()`. For tools, append the assistant result to the conversation, validate each requested function and its arguments, then append each approved output with `toolResult` before calling `complete` again.

Chained setters share the original handle. A chat or result’s `json()` aliases its document. Use [Json.copy()](std.json.md) to keep an independent snapshot. Release documents returned by `models`, `embeddings`, `getJson` and `postJson` separately. See also [std.http](std.http.md).
