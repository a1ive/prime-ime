# PRIME Notepad 预览

Markdown 由 **MD4C** 解析，用原生 LVGL 控件渲染：*斜体*以颜色区分，
`inline code`、~~删除线~~、[链接](https://example.com)和**粗体**（伪粗体）。
日本語の段落も
改行なしで続きます。

## 列表

- 第一项
- 第二项，含嵌套：
  1. one
  2. two
     - deep ◦
- [x] 已完成的任务
- [ ] 未完成的任务

### 代码块

```c
int main(void)
{
	return prime_app_main(); /* tab expanded */
}
```

#### 表格

| 输入法 | 方式 | 优先级 |
|:--|:-:|--:|
| 五笔86 | 形码 | P0 |
| 全拼 | 音码，词组与整句转换 | P0 |
| 日本語 | ローマ字かな漢字変換 | P0 |
| 粤拼 | 音码 | P1 |

> 引用：Raw 和 Preview 共用同一份源文本。
>
> > 嵌套引用

> [!WARNING]
> 图片只显示替代文字：![PRIME logo](logo.png)

---

Footnote reference[^1] and an autolink https://github.com/mity/md4c.

[^1]: 脚注显示在文末。
