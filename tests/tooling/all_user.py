import all_imported


def read_module():
    # the module is read here, so only the definitions of it can be unused
    return all_imported.dead_m()