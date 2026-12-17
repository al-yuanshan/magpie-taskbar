# magpie-taskbar · TrafficMonitor 插件

在 TrafficMonitor 任务栏和主窗口显示 Magpie 网关的实时路由、额度、状态和用量。非官方插件，只读，只访问本机 `127.0.0.1`。

## 安装

1. 按 TrafficMonitor 的位数选择压缩包（x64 或 Win32），位数必须一致。
2. 退出 TrafficMonitor，把 `magpie-taskbar.dll` 放入其 `plugins` 文件夹。
3. 启动 TrafficMonitor，在显示项目中勾选需要的 `Magpie ...` 项目。

插件“选项”会打开设置窗口，可设置端口、agent 筛选、刷新间隔、精简模型名称和各项显示长度，并可测试与 Magpie 的连接。若修改长度后任务栏宽度未更新，请重启 TrafficMonitor。

完整说明、配置项和问题反馈：https://github.com/al-yuanshan/magpie-taskbar

## 主窗口皮肤

1. 将随附的 `skins/Magpie` 文件夹复制到 TrafficMonitor 的 `skins` 目录，保留文件夹层级。
2. 在主窗口设置中选择 `Magpie` 皮肤。仅安装 DLL 不会给内置皮肤自动增加插件布局。
3. 皮肤包含上传、下载、CPU、内存和 10 个 Magpie 指标，共 14 项；大小窗口布局相同，无需开启“显示更多信息”。活动请求数与排队请求数可在任务栏中单独勾选。

皮肤使用灰色顶部标签和亮色数值。升级时覆盖整个皮肤文件夹，再重新选择皮肤或重启 TrafficMonitor。若字体或颜色没有更新，请恢复皮肤默认字体与颜色。

## 许可证

本项目为 MIT 许可，见 `LICENSE`。内含的第三方组件及其许可证全文见下文，再分发时请原样保留。

## 第三方组件与许可证

The components below are compiled into `magpie-taskbar.dll` and keep their original licenses, reproduced in full here.

This is an unofficial plugin. It is not affiliated with or endorsed by TrafficMonitor or Magpie. It only reads Magpie's local HTTP API (`127.0.0.1`).

- TrafficMonitor: https://github.com/zhongyang219/TrafficMonitor
- Magpie: https://github.com/yetone/magpie

---

### TrafficMonitor plugin interface (`PluginInterface.h`)

Source: https://github.com/zhongyang219/TrafficMonitor, commit `930f17533d6098989ebad62f210aa97d75ef174b`.

```
Copyright (c) <2019> <copyright zhongyang219>

"Anti 996" License Version 1.0 (Draft)

Permission is hereby granted to any individual or legal entity
obtaining a copy of this licensed work (including the source code,
documentation and/or related items, hereinafter collectively referred
to as the "licensed work"), free of charge, to deal with the licensed
work for any purpose, including without limitation the rights to use,
reproduce, modify, prepare derivative works of, distribute, publish
and sublicense the licensed work, subject to the following conditions:

1. The individual or the legal entity must conspicuously display,
without modification, this License and the notice on each redistributed
or derivative copy of the Licensed Work.

2. The individual or the legal entity must strictly comply with all
applicable laws, regulations, rules and standards of the jurisdiction
relating to labor and employment where the individual is physically
located or where the individual was born or naturalized; or where the
legal entity is registered or is operating (whichever is stricter). In
case that the jurisdiction has no such laws, regulations, rules and
standards or its laws, regulations, rules and standards are
unenforceable, the individual or the legal entity are required to
comply with Core International Labor Standards.

3. The individual or the legal entity shall not induce, suggest or force
its employee(s), whether full-time or part-time, or its independent
contractor(s), in any methods, to agree in oral or written form, to
directly or indirectly restrict, weaken or relinquish his or her
rights or remedies under such laws, regulations, rules and standards
relating to labor and employment as mentioned above, no matter whether
such written or oral agreements are enforceable under the laws of the
said jurisdiction, nor shall such individual or the legal entity
limit, in any methods, the rights of its employee(s) or independent
contractor(s) from reporting or complaining to the copyright holder or
relevant authorities monitoring the compliance of the license about
its violation(s) of the said license.

THE LICENSED WORK IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE COPYRIGHT HOLDER BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
OTHERWISE, ARISING FROM, OUT OF OR IN ANY WAY CONNECTION WITH THE
LICENSED WORK OR THE USE OR OTHER DEALINGS IN THE LICENSED WORK.
```

The header file also carries its own notice: `Copyright (C) by Zhong Yang 2021`.

---

### nlohmann/json 3.11.3

Source: https://github.com/nlohmann/json

```
MIT License

Copyright (c) 2013-2022 Niels Lohmann

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
