# Editors

`lynroc lsp` is a language server for any editor that has a client for one. It reads and writes on stdin and stdout.

- **Errors** as you type: of the markup, of handlers, of the lines with `@`, and those of Roc, which come a moment later
- **An outline** of the pages, components and functions of a file
- **Words** to complete: the lines with `@`, the functions of Lyn, components
- **A line about** the function under the pointer

It doesn't go to a definition, rename or format.

## Neovim

```lua
vim.filetype.add({ extension = { lynroc = 'lynroc' } })
vim.api.nvim_create_autocmd('FileType', {
  pattern = 'lynroc',
  callback = function(args)
    vim.lsp.start({
      name = 'lynroc',
      cmd = { '/path/to/lyn-roc/bin/lynroc', 'lsp' },
      root_dir = vim.fs.root(args.buf, { 'lyn.json', '.git' }),
    })
  end,
})
```

## Helix

```toml
[language-server.lynroc]
command = "/path/to/lyn-roc/bin/lynroc"
args = ["lsp"]

[[language]]
name = "lynroc"
scope = "source.lynroc"
file-types = ["lynroc"]
language-servers = ["lynroc"]
```

## VS Code

Lyn's extension ([lynjsx/lyn-editors](https://github.com/lynjsx/lyn-editors)) doesn't know `.lynroc` yet. Colours, icons and snippets will come with it; until then an extension that starts any language server can start `lynroc lsp`.
