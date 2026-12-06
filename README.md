这是开源 IDE codeblocks的一个插件，功能和SourceInsight相似，就是点击一个符号时，在contex面板显示实现或者声明。用AI写的。

我在这个定制版CodeBlocks-25.03-Turbo上测试没问题，官方版本好像有点问题。

推荐用CodeBlocks-25.03-Turbo，启动速度更快，界面更好看，网址 https://github.com/chillguy2k9/CodeBlocks-25.03-Turbo

使用方法：把"\build\bin\context_plugin.dll"和"\res\context_plugin.zip"复制到codeblocks的插件目录，然后在codeblocks里启用它。在“设置-编辑器”里有相关配置。本机需要安装clangd。

This is a plugin for the open-source IDE Code::Blocks. It functions similarly to Source Insight: when you click on a symbol, it displays its implementation or declaration in a context panel. It was written using AI.

I have tested it with this custom version, Code::Blocks-25.03-Turbo, and it works without issues; however, it seems to have some problems with the official version.

I recommend using Code::Blocks-25.03-Turbo—it features faster startup times and a more polished user interface. You can find it here: https://github.com/chillguy2k9/CodeBlocks-25.03-Turbo

Instructions: Copy "\build\bin\context_plugin.dll" and "\res\context_plugin.zip" into the Code::Blocks plugins directory, then enable the plugin within Code::Blocks. You can find the relevant configuration settings under "Settings" > "Editor". Note that `clangd` must be installed on your system.



<img width="1451" height="943" alt="2026-12-06_171645" src="https://github.com/user-attachments/assets/f7739c8f-880e-4dc9-a424-c7bb371112e2" />
