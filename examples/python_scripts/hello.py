# Wingman Python getting-started example
# A minimal counterpart of hello_world.lua: KV store + notifications.
#
# Naming convention: every module function is exposed under both its camelCase
# original name and a snake_case alias (e.g. enableAutoSave may also be written
# enable_auto_save). Writing snake_case consistently is recommended, matching
# the stubs provided by libs/python/typing.

import wingman

print("=== Python Getting-Started Example ===")

# ========== KV store ==========

wingman.kv.set("demo:name", "Wingman")
wingman.kv.set("demo:count", "1")

print("name =", wingman.kv.get("demo:name"))
print("exists('demo:name') =", wingman.kv.exists("demo:name"))

# Native counter (no read-modify-write needed)
wingman.kv.incr("demo:count")
print("count after incr =", wingman.kv.get("demo:count"))

# Expiring key: vanishes automatically after 30 seconds
wingman.kv.set("demo:tmp", "soon-gone")
wingman.kv.expire("demo:tmp", 30)
print("ttl('demo:tmp') =", wingman.kv.ttl("demo:tmp"))

# ========== Notifications ==========

wingman.notify.info("Python script running")
wingman.notify.toast("demo", "Python script finished")

# ========== Cleanup ==========

wingman.kv.delete(["demo:name", "demo:count", "demo:tmp"])

print("=== Done ===")
