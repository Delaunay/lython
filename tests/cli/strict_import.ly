try:
    import no_such_module_xyz
except ModuleNotFoundError:
    print('caught')