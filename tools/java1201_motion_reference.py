"""Reproduce 1.20.1 movement, collision and boat fixtures with a local client."""

import argparse
import hashlib
from pathlib import Path

import jpype
from jpype import JBoolean, JClass, JDouble, JFloat


CLIENT_SHA1 = "0c3ec587af28e5a785c0b4a7b8a30f9a8f78f838"


def start_client(args):
    if hashlib.sha1(args.client.read_bytes()).hexdigest() != CLIENT_SHA1:
        raise SystemExit("Expected the unmodified Java Edition 1.20.1 client")

    libraries = sorted(args.libraries.rglob("*.jar"))
    if not libraries:
        raise SystemExit("Expected a directory of 1.20.1 runtime libraries")

    jpype.startJVM(
        args.jvm or jpype.getDefaultJVMPath(),
        "-Xmx384m",
        "-XX:ActiveProcessorCount=1",
        "-Djava.awt.headless=true",
        classpath=[str(args.client), *map(str, libraries)],
    )

    # Version detection and registry bootstrap precede entity class initialization.
    JClass("aa").a()
    JClass("acs").a()


def components(vector):
    cls = vector.getClass()
    x = float(cls.getField("c").getDouble(vector))
    z = float(cls.getField("e").getDouble(vector))
    return x.hex(), z.hex()


def input_vectors(entity, vector):
    method = entity.getDeclaredMethod("a", vector.class_, JFloat.class_, JFloat.class_)
    method.setAccessible(True)

    examples = [
        (1, 0, 0, 0.1),
        (1, 1, 39, 0.1),
        (1, 1, -127, 0.02),
        (0.0002, 0, 0, 0.1),
        (0.0004, 0, 0, 0.1),
        (1, -1, 33, 0.13),
    ]

    for forward, right, yaw, speed in examples:
        x = JFloat(JFloat(-right) * JFloat(0.98))
        z = JFloat(JFloat(forward) * JFloat(0.98))
        result = method.invoke(None, vector(x, 0, z), JFloat(speed), JFloat(yaw))
        print("vector", forward, right, yaw, speed, *components(result))


def collision_sweeps(entity, vector):
    bounds = JClass("eed")
    method = entity.getDeclaredMethod("a", vector.class_, bounds.class_, JClass("java.util.List").class_)
    method.setAccessible(True)

    shapes = JClass("java.util.ArrayList")()
    box = JClass("eey").class_.getDeclaredMethod("a", *([JDouble.class_] * 6))
    shapes.add(box.invoke(None, 1.0, 1.0, 1.0, 2.0, 3.0, 2.0))

    radius = JFloat(0.6) / 2
    body = bounds(0.5 - radius, 1.0, 0.5 - radius, 0.5 + radius, 1 + JFloat(1.8), 0.5 + radius)
    for x, z in [(0.3, 0.4), (0.4, 0.3), (0.4, 0.4)]:
        result = method.invoke(None, vector(x, 0, z), body, shapes)
        print("corner", x, z, *components(result))

    for overlap in (0.0, 5e-8, 2e-7):
        for x, z, delta in (
            (0.5, 1 - radius + overlap, 0.4),
            (1 - radius + overlap, 1.5, 0.4),
            (2 + radius - overlap, 1.5, -0.4),
        ):
            body = bounds(x - radius, 1.0, z - radius, x + radius, 1 + JFloat(1.8), z + radius)
            result = method.invoke(None, vector(delta, 0, 0), body, shapes)
            print("edge", overlap, x, z, delta, *components(result))


def restored_block_vectors():
    shapes = JClass("eey").class_
    operand = JClass("efb").class_
    operation = JClass("eem").class_
    intersects = shapes.getDeclaredMethod("c", operand, operand, operation)
    intersection = operation.getField("i").get(None)
    box = shapes.getDeclaredMethod("a", *([JDouble.class_] * 6))
    block = box.invoke(None, 1.0, 0.0, 0.0, 2.0, 1.0, 1.0)
    radius = JFloat(0.6) / 2

    for overlap in (-2e-7, 0.0, 5e-8, 2e-7, 0.25):
        x = 1 - radius + overlap
        player = box.invoke(None, x - radius, 0.0, 0.5 - radius, x + radius, JDouble(JFloat(1.8)), 0.5 + radius)
        print("restored", overlap, bool(intersects.invoke(None, block, player, intersection)))


def field(owner, key):
    member = owner.class_.getDeclaredField(key)
    member.setAccessible(True)
    return member


def packet_bytes(packet):
    buffer_type = JClass("sf")
    buffer = buffer_type(JClass("io.netty.buffer.Unpooled").buffer())
    try:
        packet.getClass().getMethod("a", buffer_type.class_).invoke(packet, buffer)
        return JClass("io.netty.buffer.ByteBufUtil").hexDump(buffer)
    finally:
        buffer.release()


def boat_vectors():
    boat = JClass("cah")
    entity = JClass("bfj")
    media = JClass("cah$a")
    passengers = field(entity, "r")
    turn = field(boat, "r")
    controls = boat.class_.getMethod("a", *([JBoolean.class_] * 4))
    set_yaw = boat.class_.getMethod("a_", JFloat.class_)
    velocity = boat.class_.getMethod("o", *([JDouble.class_] * 3))
    floating = boat.class_.getDeclaredMethod("D")
    rowing = boat.class_.getDeclaredMethod("E")
    floating.setAccessible(True)
    rowing.setAccessible(True)

    # These methods run without a level. Rowing only needs a nonempty passenger list.
    def occupied():
        hull = boat(None, 0.0, 0.0, 0.0)
        passengers.set(hull, JClass("com.google.common.collect.ImmutableList").of(boat(None, 0.0, 0.0, 0.0)))
        return hull

    def motion(hull):
        vector = hull.dl()
        xyz = [float(field(JClass("eei"), key).getDouble(vector)).hex() for key in "cde"]
        return (*xyz, float(hull.dy()).hex())

    for medium in ("e", "b", "c", "a", "d"):
        hull = occupied()
        field(boat, "aM").set(hull, field(media, medium).get(None))
        field(boat, "aK").setDouble(hull, 0.375)
        field(boat, "aL").setFloat(hull, JFloat(0.6))
        turn.setFloat(hull, JFloat(1.25))
        set_yaw.invoke(hull, JFloat(12.25))
        velocity.invoke(hull, JDouble(0.25), JDouble(0.02), JDouble(-0.125))
        controls.invoke(hull, False, True, True, False)
        floating.invoke(hull)
        rowing.invoke(hull)
        print("boat", medium, *motion(hull), float(turn.getFloat(hull)).hex())

    keys = [
        (True, False, False, False),
        (False, True, False, False),
        (True, True, False, False),
        (False, False, True, True),
        (False, False, False, True),
    ]

    for command in keys:
        hull = occupied()
        controls.invoke(hull, *command)
        rowing.invoke(hull)
        data = field(entity, "am").get(hull)
        get_value = data.getClass().getMethod("b", JClass("aby").class_)
        paddles = [bool(get_value.invoke(data, field(boat, key).get(None))) for key in "jk"]
        print("keys", command, *motion(hull), *paddles)

    clamp_view = boat.class_.getDeclaredMethod("b", entity.class_)
    clamp_view.setAccessible(True)
    hull = occupied()
    rider = boat(None, 0.0, 0.0, 0.0)
    for view, heading in [(120, 0), (-120, 0), (350, 10), (180, 0)]:
        set_yaw.invoke(hull, JFloat(heading))
        set_yaw.invoke(rider, JFloat(view))
        clamp_view.invoke(hull, rider)
        print("rider", view, heading, float(rider.dy()).hex())

    hull = boat(None, 1.25, -2.5, 10.0)
    set_yaw.invoke(hull, JFloat(12.25))
    print("paddles", packet_bytes(JClass("zz")(True, False)))
    print("vehicle", packet_bytes(JClass("zy")(hull)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("client", type=Path)
    parser.add_argument("libraries", type=Path)
    parser.add_argument("--jvm", help="Path to the JVM shared library")
    start_client(parser.parse_args())

    entity = JClass("bfj").class_
    vector = JClass("eei")
    input_vectors(entity, vector)
    collision_sweeps(entity, vector)
    restored_block_vectors()
    boat_vectors()


if __name__ == "__main__":
    main()
