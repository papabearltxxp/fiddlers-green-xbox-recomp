# Xbox Static Recompilation Toolchain
# Usage: py -3 -m tools.<module> <args>
#   tools.xbe_parser    - Parse XBE header and sections
#   tools.disasm        - Disassemble and detect functions
#   tools.func_id       - Identify library functions (CRT, RenderWare, etc.)
#   tools.debug_symbols - Recover source-file names from a debug build's __FILE__ strings
#   tools.recomp        - Translate x86 to C (static recompiler)


# capstone decodes everything it is given at once, although most callers here stop after a few instructions,
# and the search for routines looks at the same places over and over. So: the same stream in growing
# portions, and what has been decoded near the start of a stream is remembered. An x86 instruction depends
# on nothing but its own bytes and address, and both are compared, so the results are the same.
def _portions():
    try:
        import capstone
    except ImportError:
        return
    whole = capstone.Cs.disasm

    def disasm(self, code, offset, count=0):
        if count:
            yield from whole(self, code, offset, count)
            return
        code = code if isinstance(code, bytes) else bytes(code)
        known = self.__dict__.setdefault('_known', {})
        at, n, given, end = 0, 4, 0, len(code)
        while at < end:
            if given < 200:
                old = known.get(offset + at)
                if old is not None and code.startswith(old[1], at):
                    given += 1
                    at += len(old[1])
                    yield old[0]
                    continue
            got = 0
            start = at
            for insn in whole(self, code[start:start + 15 * n], offset + start, n):
                got += 1
                size = insn.size
                if given < 200:
                    if len(known) > 50000:
                        known.clear()
                    known[offset + at] = (insn, code[at:at + size])
                given += 1
                at += size
                yield insn
            if got < n:
                return
            n = min(n * 2, 256)

    capstone.Cs.disasm = disasm

    # The names of registers never change either; asking the library costs more than half of the whole translation.
    ask = capstone.Cs.reg_name
    names = {}

    def reg_name(self, reg_id, default=None):
        k = (self.arch, reg_id, default)
        if k not in names:
            names[k] = ask(self, reg_id, default)
        return names[k]

    capstone.Cs.reg_name = reg_name

    # The same copy of each decoded instruction, made in two steps instead of six.
    import ctypes
    raw = capstone._cs_insn
    detail = dict((f[0], f[1]) for f in raw._fields_)['detail']._type_

    def init(self, cs, all_info):
        self._raw = raw.from_buffer_copy(all_info)
        self._cs = cs
        if cs._detail and self._raw.id != 0:
            self._raw.detail = ctypes.pointer(detail.from_buffer_copy(all_info.detail.contents))

    capstone.CsInsn.__init__ = init


_portions()

# Millions of small objects and hardly any cycles: look for those less often.
import gc
gc.set_threshold(200000, 20, 100)
