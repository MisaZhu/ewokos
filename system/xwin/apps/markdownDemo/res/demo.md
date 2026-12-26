# EwokOS Markdown Widget

Welcome to the **Widget++ Markdown** renderer — a native C++ control for
CommonMark/GFM documents, with *emphasis*, ***bold italic***, ~~strikethrough~~,
`inline code` and [links](https://github.com/MisaZhu/EwokOS).

## Text & inline math

- **Bold text**, *italic text* and 中文排版支持。
- Inline math: $E = mc^2$, $\alpha^2 + \beta^2 = \gamma^2$, $\frac{a+b}{2}$
  and $\sqrt{x^2 + y^2}$.
- Code span: `Markdown* md = new Markdown(doc);`
- Bare autolink: <https://github.com/MisaZhu/EwokOS>

## Lists

1. Ordered first
2. Ordered second
   - nested bullet *with emphasis*
   - nested bullet with `code`
3. Ordered third

- [x] Parse CommonMark blocks
- [x] Render GFM tables
- [ ] Add even more features

## Quote

> Markdown is a plain text format for writing structured documents.
> This quote is rendered with a soft indigo bar.

## Table

| Feature | Syntax | Status |
| :--- | :---: | ---: |
| Heading | `# Title` | Done |
| Table | `\| a \| b \|` | Done |
| Math | `$x^2$` | Done |
| SVG | ```` ```svg ```` | Done |

## Code

```cpp
Markdown* md = new Markdown(doc);
md->setBasePath(X::getResFullName("res"));
md->setClass("flex-1 bg-white rounded-2xl p-6");
```

## Image and SVG flowchart

![Ewok emblem](ewok.png)

![Markdown pipeline flowchart](flowchart.svg)

```svg
<svg xmlns="http://www.w3.org/2000/svg" width="200" height="64" viewBox="0 0 200 64">
  <rect x="1" y="1" width="198" height="62" rx="12" fill="#eef2ff" stroke="#6366f1" stroke-width="2"/>
  <circle cx="36" cy="32" r="16" fill="#6366f1"/>
  <path d="M 28 32 L 34 38 L 45 25" fill="none" stroke="#ffffff" stroke-width="4" stroke-linecap="round" stroke-linejoin="round"/>
  <rect x="68" y="20" width="110" height="8" rx="4" fill="#a5b4fc"/>
  <rect x="68" y="36" width="74" height="8" rx="4" fill="#c7d2fe"/>
</svg>
```

## Display math

$$
\int_0^\infty e^{-x^2}\,dx = \frac{\sqrt{\pi}}{2}
$$

$$
\sum_{i=1}^{n} i^2 = \frac{n(n+1)(2n+1)}{6}, \qquad \vec{v} = \frac{d\vec{r}}{dt}
$$

$$
\begin{pmatrix} a & b \\ c & d \end{pmatrix}
\begin{pmatrix} x \\ y \end{pmatrix}
= \begin{pmatrix} ax + by \\ cx + dy \end{pmatrix}
$$

$$
\lim_{x \to 0} \frac{\sin x}{x} = 1, \quad
\left( \frac{1}{n} \sum_{i=1}^{n} x_i \right)
$$

## Final notes

Scroll this document with the **mouse wheel**, **drag** the page, drag the
scrollbar, or click inside it and use the **arrow keys**, **Space**, **Home**
and **End**.
