# Wingman event subscription + FSM state machine example
# A typical pairing of the event module (on/once/emit/off) with the fsm module
# (create/state/transition/dispatch): state machine transitions are re-emitted
# onto the event bus, and the event bus drives the state machine.
#
# System event sources (process/window/file changes) live in the systemwatch /
# filewatcher modules; they share the same subscription surface as the custom
# events used here.

import wingman

print("=== Events + State Machine Example ===")

# ========== Event subscription ==========

fired = []

def on_login(msg):
    fired.append(("login", msg["payload"]))
    print("received login event, payload =", msg["payload"])

# on returns a subscription id, off(id) unsubscribes; the third argument name
# is passed positionally (optional, helps identify listeners via listeners())
sub_id = wingman.event.on("demo.login", on_login, "login-watcher")

# once fires exactly one time
wingman.event.once("demo.boot", lambda msg: print("boot event (once, fired just once)"))

# emit's meta can carry source / correlationId / priority
wingman.event.emit("demo.boot", {"v": 1})
wingman.event.emit("demo.login", {"user": "alice"}, {"source": "demo-script"})
wingman.event.emit("demo.login", {"user": "bob"})

print("login fire count =", len(fired))
print("demo.login listener count =", len(wingman.event.listeners("demo.login")))

# ========== State machine ==========

# create returns a machine id; state/transition attach callbacks and transitions
machine = wingman.fsm.create("task_flow", "idle")
wingman.fsm.state(machine, "idle")
# Callbacks all take positional arguments (the binding layer accepts no
# keyword arguments): state(machine, name, onEnter?, onExit?)
wingman.fsm.state(machine, "running", lambda ctx: print("entered running, event =", ctx["event"]))
wingman.fsm.state(machine, "done")

# transition(machine, from, to, on?, guard?, action?)
wingman.fsm.transition(machine, "idle", "running", "start")
wingman.fsm.transition(machine, "running", "done", "finish", None,
                       lambda ctx: print("transition action fired, arrived at =", ctx["to"]))

print("initial state =", wingman.fsm.current(machine))
wingman.fsm.dispatch(machine, "start")
print("after dispatch start =", wingman.fsm.current(machine))
wingman.fsm.dispatch(machine, "finish")
print("after dispatch finish =", wingman.fsm.current(machine))

# Undefined transitions are rejected (returns False, state unchanged)
print("illegal transition result =", wingman.fsm.dispatch(machine, "start"))
print("final state =", wingman.fsm.current(machine))

# ========== Unsubscribing ==========

print("off(sub_id) =", wingman.event.off(sub_id))
print("=== Done ===")
