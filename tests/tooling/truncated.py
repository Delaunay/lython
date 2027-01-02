# a name the entry module and the imported module both define: `find_definition` answers the two,
# and `max_results` of one cuts one of them
import shadowed


def f(a, b=1):
    return a + b
