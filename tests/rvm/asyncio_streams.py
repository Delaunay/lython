# asyncio streams: an echo server on 127.0.0.1 (port 0: a free port) and its clients
import asyncio


async def handle_echo(reader, writer):
    # upper cases each line until the end of the stream
    while True:
        line = await reader.readline()
        if not line:
            break
        writer.write(line.upper())
        await writer.drain()
    writer.close()
    await writer.wait_closed()


async def client(port, i):
    reader, writer = await asyncio.open_connection("127.0.0.1", port)
    writer.write(f"client {i}\n".encode())
    await writer.drain()
    reply = await reader.readline()
    writer.close()
    await writer.wait_closed()
    return reply


async def show_echo():
    server = await asyncio.start_server(handle_echo, "127.0.0.1", 0)
    host, port = server.sockets[0].getsockname()[:2]
    print(host, port > 0, server.is_serving())

    reader, writer = await asyncio.open_connection("127.0.0.1", port)
    print(writer.get_extra_info("peername") == ("127.0.0.1", port),
          writer.get_extra_info("sockname")[0], writer.can_write_eof(), writer.is_closing())
    for line in [b"hello\n", b"world\n"]:
        writer.write(line)
        await writer.drain()
        print(await reader.readline())
    writer.writelines([b"a", b"b", b"c\n"])
    print(await reader.readuntil(b"\n"))

    # more than the buffers of the sockets: drain waits for the writes
    big = (b"x" * 50000 + b"\n") * 20
    writer.write(big)
    await writer.drain()
    data = await reader.readexactly(len(big))
    print(len(data), data[:3], data[-2:])

    # the end of the writes: the server answers the last partial line and closes
    writer.write(b"partial")
    writer.write_eof()
    print(await reader.read())
    print(reader.at_eof(), await reader.read(), await reader.readline())
    writer.close()
    await writer.wait_closed()
    print(writer.is_closing())

    # many clients at once, two tasks draining one writer
    print(await asyncio.gather(*(client(port, i) for i in range(5))))
    reader, writer = await asyncio.open_connection("127.0.0.1", port)
    writer.write(b"y" * 30000 + b"\n")
    writer.write(b"z" * 30000 + b"\n")
    await asyncio.gather(writer.drain(), writer.drain())
    print(len(await reader.readline()), len(await reader.readline()))
    writer.close()
    await writer.wait_closed()

    server.close()
    await server.wait_closed()
    print(server.is_serving(), server.sockets)
    return port


async def show_serve_forever():
    server = await asyncio.start_server(handle_echo, "127.0.0.1", 0)
    port = server.sockets[0].getsockname()[1]
    async with server:
        serving = asyncio.create_task(server.serve_forever())
        print(await client(port, "forever"))
        serving.cancel()
        try:
            await serving
        except asyncio.CancelledError:
            print("serve_forever cancelled", server.is_serving())


async def show_errors(port):
    # the port of the closed server: nothing listens
    try:
        await asyncio.open_connection("127.0.0.1", port)
    except ConnectionRefusedError:
        print("ConnectionRefusedError")
    server = await asyncio.start_server(handle_echo, "127.0.0.1", 0)
    used = server.sockets[0].getsockname()[1]
    try:
        await asyncio.start_server(handle_echo, "127.0.0.1", used)
    except OSError as e:
        print("OSError", type(e).__name__)
    server.close()
    await server.wait_closed()


async def show_reader():
    # a StreamReader fed by hand
    r = asyncio.StreamReader()
    r.feed_data(b"line1\nline2\nrest")
    r.feed_eof()
    print(await r.readline(), await r.readuntil(b"2"), await r.read(2), await r.read())
    try:
        await r.readexactly(3)
    except asyncio.IncompleteReadError as e:
        print("IncompleteReadError", e.partial, e.expected, e)
    r = asyncio.StreamReader()
    r.feed_data(b"no separator")
    r.feed_eof()
    try:
        await r.readuntil(b"!")
    except asyncio.IncompleteReadError as e:
        print("IncompleteReadError", e.partial, e.expected)

    r = asyncio.StreamReader(limit=4)
    r.feed_data(b"too long line\nok\n")
    try:
        await r.readline()
    except ValueError as e:
        print("ValueError", e)
    r = asyncio.StreamReader()

    async def feed():
        await asyncio.sleep(0.001)
        r.feed_data(b"a\nb")
        await asyncio.sleep(0.001)
        r.feed_data(b"\n")
        r.feed_eof()

    feeding = asyncio.create_task(feed())
    print([line async for line in r])
    await feeding

    # one reader at a time
    r = asyncio.StreamReader()
    first = asyncio.create_task(r.readline())
    await asyncio.sleep(0)
    try:
        await r.readexactly(1)
    except RuntimeError as e:
        print("RuntimeError", e)
    r.feed_data(b"x\n")
    print(await first)
    try:
        await r.readuntil(b"")
    except ValueError as e:
        print("ValueError", e)


async def main():
    port = await show_echo()
    await show_serve_forever()
    await show_errors(port)
    await show_reader()


asyncio.run(main())
