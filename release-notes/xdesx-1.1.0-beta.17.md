# xdesx 1.1.0-beta.17

## 简体中文

- 修复 beta.16 中从启动器打不开 Ubuntu 程序的问题。启动请求被 xdesx 当成无效请求丢弃了，现在恢复正常。另外加了测试，检查面板发出的各种启动请求都会被接受。
- 其余内容与 beta.16 相同。

横屏冷启动时手机屏上的触控板只占一部分，这个问题还在排查。默认仍为兼容桌面。

## English

- Fixes Ubuntu programs not opening from the launcher in beta.16. xdesx dropped the launch request as invalid. A new test checks that every launch request the panel sends is accepted.
- Everything else is the same as beta.16.

When the phone starts in landscape, the touchpad on the phone screen covers only part of it. This is still being investigated. The compatible desktop remains the default.
