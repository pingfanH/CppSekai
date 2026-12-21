// chartdl_feature.hpp —— chartdl（谱面下载器）总开关。
//
// true（默认）：
//   * 发布包带 chartdl.exe（package.sh grep 这个文件来决定）；
//   * 游戏内显示「音乐商店 / 下载谱面」入口：选曲抽屉格子、原生菜单项、
//     空列表时的下载按钮、教学里的 chartdl 引导（dl_* 那一整条分支）。
// false：发布包和游戏内下载入口全部隐藏。
//
// 这个文件是**唯一事实源**：代码入口与打包脚本读的是同一个常量。
// 要改：只改下面这一行，重新编译、打包即可，别的文件都不用动。
#pragma once

constexpr bool kChartDlEnabled = true;
