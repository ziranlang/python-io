import io


def reader(text, newline=None):
    return io.TextIOWrapper(io.BytesIO(text.encode()), encoding='utf-8', newline=newline)


for newline in (None, '', '\n', '\r', '\r\n'):
    with reader('a' * 8191 + '\r\n𝄞x\r\ny\rz\n', newline) as stream:
        first = stream.readline()
        print(len(first), repr(first[-3:]), stream.tell())
        print(repr(stream.readline(1)), repr(stream.read(2)), repr(stream.read()))
    with reader('𝄞\r\nα\r\n😀\x00z', newline) as stream:
        print(repr(stream.read(0)), repr(stream.read(1)), stream.tell())
        print(repr(stream.readline(2)), repr(stream.read(3)), stream.tell())
        print(repr(stream.read()), stream.tell())
for prefix in (8189, 8190, 8191):
    with reader('a' * prefix + '😀' + 'b' * 8192 + '𝄞') as stream:
        part = stream.read(prefix + 1)
        print(len(part), part[-1], stream.tell())
        end = stream.read()
        print(len(end), end[-1], stream.tell())
