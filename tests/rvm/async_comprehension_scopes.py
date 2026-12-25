import asyncio


async def agen(n):
    for i in range(n):
        yield i


async def value(x):
    return x * 10


def make():
    # an asynchronous comprehension makes the generator expression asynchronous
    return ([x async for x in agen(3)] for _ in range(2))


def awaits():
    # an asynchronous generator expression inside a comprehension: the list is not async
    return [(await value(x) for x in range(n)) for n in (1, 2)]


async def main():
    async for lst in make():
        print(lst)
    for gen in awaits():
        print([v async for v in gen])
    print([[await value(x) for x in range(2)] for _ in range(2)])


asyncio.run(main())
