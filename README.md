> upsilon version created by deepseek flash.

## nb-manager

nb-manager-upsilon 是用于 upsilon(HP Prime port) 的文件管理器。
它能够访问计算器`C:\`上的所有数据。

### 特色

双栏操作，完全的触屏支持，比较方便。

![](/img/nbmanager-home.jpg)

hex 预览、代码预览。

> 这不是代码编辑器，没有提供更多功能，例如代码高亮没有实现。

![](/img/nbmanager-preview.jpg)

### 下载 / Download

预编译 ELF 见 [Release v1.1](https://github.com/nbprime-team/nb-manager-upsilon/releases/tag/v1.1)：

- `fm.elf` — 中文界面 / Chinese UI
- `fmen.elf` — English UI / 英文界面

两个 ELF 都是 HP Prime G1 的 Upsilon 外部应用；复制选中的 ELF 到计算器 `C:\APPS\`，然后从 External 应用启动。
Both ELFs are Upsilon external apps for the HP Prime G1; copy the chosen ELF to `C:\APPS\` and launch it from the External app.

```bash
gh release download v1.1 -R nbprime-team/nb-manager-upsilon -D .
```

更多信息请查看 [DESIGN.md](/DESIGN.md)
