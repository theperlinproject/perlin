"""Reproduce the isolated input, corner and edge vectors in java189_movement_selftest."""

import argparse
import hashlib
from pathlib import Path

import jpype
from jpype import JClass, JDouble, JFloat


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


if __name__ == "__main__":
    main()
