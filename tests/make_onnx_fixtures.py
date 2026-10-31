"""Write tiny synthetic ONNX models for adapter tests; no trained AI is included.

Only Python's standard library is required. The small protobuf encoder writes
the public ONNX IR schema: https://github.com/onnx/onnx/blob/main/onnx/onnx.proto3
Run from the project root. Files stay under build/onnx-fixtures.
"""
from pathlib import Path
import math
import struct


def varint(value):
    result = bytearray()
    while value > 127:
        result.append((value & 127) | 128)
        value >>= 7
    result.append(value)
    return bytes(result)


def integer(field, value):
    return varint(field << 3) + varint(value)


def blob(field, value):
    if isinstance(value, str):
        value = value.encode("utf-8")
    return varint((field << 3) | 2) + varint(len(value)) + value


def value_info(name, dtype, dims):
    shape = b"".join(blob(1, blob(2, d) if isinstance(d, str) else integer(1, d)) for d in dims)
    tensor_type = integer(1, dtype) + blob(2, shape)
    return blob(1, name) + blob(2, blob(1, tensor_type))


def tensor(name, dtype, dims, raw):
    return b"".join(integer(1, d) for d in dims) + integer(2, dtype) + blob(8, name) + blob(9, raw)


def node(op, inputs, outputs, attrs=()):
    return (b"".join(blob(1, n) for n in inputs) + b"".join(blob(2, n) for n in outputs)
            + blob(4, op) + b"".join(blob(5, a) for a in attrs))


def model(nodes, inputs, outputs, initializers=()):
    graph = (b"".join(blob(1, n) for n in nodes) + blob(2, "Keyper_SYNTHETIC_TEST_ONLY")
             + b"".join(blob(5, t) for t in initializers)
             + b"".join(blob(11, t) for t in inputs) + b"".join(blob(12, t) for t in outputs))
    return integer(1, 8) + blob(2, "Keyper-adapter-test") + blob(7, graph) + blob(8, integer(2, 13))


out = Path("build/onnx-fixtures")
out.mkdir(parents=True, exist_ok=True)
input_info = value_info("events", 1, [1, 32, 2])
output_info = value_info("risk_score", 1, [1, 1])
axes = blob(1, "axes") + integer(20, 7) + integer(8, 1) + integer(8, 2)
keepdims = blob(1, "keepdims") + integer(20, 2) + integer(3, 0)
mean = node("ReduceMean", ["events"], ["mean"], [axes, keepdims])
reshape = node("Reshape", ["mean", "output_shape"], ["risk_score"])
shape = tensor("output_shape", 7, [2], struct.pack("<qq", 1, 1))
(out / "mean.onnx").write_bytes(model([mean, reshape], [input_info], [output_info], [shape]))


def constant(name, score, inp=input_info, output=output_info, extra_input=False):
    t = tensor("constant_value", 1, [1, 1], struct.pack("<f", score))
    attr = blob(1, "value") + integer(20, 4) + blob(5, t)
    c = node("Constant", [], ["risk_score"], [attr])
    inputs = [inp]
    if extra_input:
        inputs.append(value_info("hidden_state", 1, [1, 1]))
    (out / name).write_bytes(model([c], inputs, [output]))


constant("probability.onnx", 0.75)
constant("logit.onnx", 0.0)
constant("large-logit.onnx", 1000.0)
constant("negative-logit.onnx", -1000.0)
constant("nan.onnx", math.nan)
constant("infinity.onnx", math.inf)
constant("range.onnx", 1.25)
constant("wrong-name.onnx", 0.5, inp=value_info("other_input", 1, [1, 32, 2]))
constant("wrong-dtype.onnx", 0.5, inp=value_info("events", 11, [1, 32, 2]))
constant("wrong-shape.onnx", 0.5, inp=value_info("events", 1, [1, 64, 2]))
constant("dynamic-shape.onnx", 0.5, inp=value_info("events", 1, [1, "N", 2]))
constant("external-state.onnx", 0.5, extra_input=True)

example = Path("models/model-contract.example.ini").read_text(encoding="utf-8")
confirmed = example.replace("confirmed=0", "confirmed=1").replace("UNCONFIRMED-model-version", "SYNTHETIC-TEST-v1")
(out / "identity.ini").write_text(confirmed, encoding="utf-8")
(out / "sigmoid.ini").write_text(confirmed.replace("score_transform=identity", "score_transform=sigmoid"), encoding="utf-8")
print(f"Synthetic ONNX fixtures written to {out}")
