const std = @import("std");

extern fn malloc(size: usize) ?[*]u8;
extern fn free(ptr: ?*anyopaque) void;

export fn rbx_zstd_decompress(
    ctx: ?*anyopaque,
    src: [*]const u8,
    src_len: usize,
    dst: [*]u8,
    dst_len: usize,
) callconv(.c) usize {
    _ = ctx;
    if (src_len == 0) return 0;
    if (dst_len == 0) return 0;

    const out_cap = std.math.add(usize, dst_len, std.compress.zstd.block_size_max) catch return 0;
    const out_raw = malloc(out_cap) orelse return 0;
    defer free(out_raw);

    var in_reader: std.Io.Reader = .fixed(src[0..src_len]);
    var out_writer: std.Io.Writer = .fixed(out_raw[0..out_cap]);
    const win_len: u32 = @intCast(@min(dst_len, std.compress.zstd.default_window_len));
    var zstd_stream: std.compress.zstd.Decompress = .init(&in_reader, &.{}, .{ .window_len = win_len });

    const written = zstd_stream.reader.streamRemaining(&out_writer) catch return 0;
    if (written > dst_len) return 0;
    @memcpy(dst[0..written], out_raw[0..written]);
    return written;
}
