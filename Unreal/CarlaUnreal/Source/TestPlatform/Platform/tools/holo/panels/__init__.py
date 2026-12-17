"""工具面板包：每个 `.py` 就是一个工具，由 holo_tools.py 自动发现。

新工具模板
----------
    ID = 'my_tool'
    ORDER = 40
    TITLE = '我的工具'
    SUBTITLE = '一句话说明'

    def create(ctx):
        return MyWidget(ctx)

ctx.options  -- 启动参数（tex / world / alpha / module）
ctx.compositor() -- 共享的实时合成器（懒加载）
ctx.reset()  -- 丢弃合成器缓存（启动器「重新读取贴图」时调用）
"""
