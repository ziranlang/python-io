import io


data = 'a\r\nb\r\n😀\r\nc\r𝄞z'.encode()
with io.TextIOWrapper(io.BytesIO(data), encoding='utf-8') as stream:
    for _ in range(8):
        char = stream.read(1)
        cookie = stream.tell()
        print(repr(char), cookie, repr(stream.read(1)))
        stream.seek(cookie)

for suffix in ('\n😀', '𝄞' * 8, 'ééé', '\n甲乙丙', 'z'):
    data = ('x\r' + suffix).encode()
    with io.TextIOWrapper(io.BytesIO(data), encoding='utf-8') as stream:
        print(stream.read(1), stream.tell(), repr(stream.read()))
