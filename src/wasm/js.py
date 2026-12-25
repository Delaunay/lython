"""JavaScript from python (the JSPI bundle of the playground, lython-jspi.js)

    await fetch_text(url)   the body of `url` (the browser's fetch: CORS applies), as text; the
                            other tasks run meanwhile. OSError when the request fails. Needs the
                            'network' capability
"""
import asyncio
import _js


async def fetch_text(url):
    loop = asyncio.get_running_loop()
    future = loop.create_future()
    watch = loop._watch(future)
    _js.fetch_start(str(url), watch)
    try:
        await future
    finally:
        loop._unwatch(watch)
    return _js.fetch_result(watch)
