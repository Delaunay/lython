import time

t0 = time.time()
m0 = time.monotonic()
p0 = time.perf_counter()
time.sleep(0.01)
print(time.time() >= t0, time.monotonic() - m0 >= 0.009, time.perf_counter() > p0, type(time.time_ns()).__name__)
print(time.monotonic_ns() > 0, time.perf_counter_ns() > 0, time.process_time() >= 0, t0 > 1.6e9)
g = time.gmtime(0)
print(g, g.tm_year, g.tm_yday, g[0], len(g), tuple(g), g.tm_zone)
g2 = time.gmtime(1700000000.75)
print(g2, time.strftime("%Y-%m-%d %H:%M:%S %j %a %b", g2), time.asctime(g2))
print(time.strftime("%%Y=%Y", (2024, 2, 29, 13, 5, 9, 3, 60, 0)), time.asctime((2024, 2, 29, 13, 5, 9, 3, 60, 0)))
st = time.struct_time((2020, 1, 2, 3, 4, 5, 3, 2, 0))
print(st, st.tm_mon, st == (2020, 1, 2, 3, 4, 5, 3, 2, 0), isinstance(st, tuple))
lt = time.localtime(1700000000)
print(abs(time.mktime(lt) - 1700000000) < 1, len(time.ctime(0)) == 24, time.localtime().tm_year >= 2024)
try:
    time.sleep(-1)
except ValueError as e:
    print("ValueError:", e)
try:
    time.struct_time((1, 2))
except TypeError as e:
    print("TypeError:", e)
print(time.get_clock_info("monotonic").monotonic, isinstance(time.timezone, int), len(time.tzname))
