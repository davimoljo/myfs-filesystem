<div align="center">

# 💾 myFS

**Um sistema de arquivos estilo Unix, baseado em i-nodes, escrito do zero em C e rodando sobre um disco virtual.**

<a href="README.md"><img src="https://img.shields.io/badge/Read%20in-English-1F6FEB?style=for-the-badge" alt="Read in English"></a>
<a href="README.pt-BR.md"><img src="https://img.shields.io/badge/Ler%20em-Portugu%C3%AAs-2DA44E?style=for-the-badge" alt="Ler em Português"></a>

<br/><br/>

<img src="https://img.shields.io/badge/C-00599C?style=for-the-badge&logo=c&logoColor=white" alt="C">
<img src="https://img.shields.io/badge/Linux%20%2F%20WSL-FCC624?style=for-the-badge&logo=linux&logoColor=black" alt="Linux / WSL">

</div>

---

## 📖 Sobre

O **myFS** é um sistema de arquivos construído do zero para entender o que realmente acontece por baixo de `open()`, `read()` e `write()`.

Ele roda sobre um **disco virtual**: um arquivo comum da sua máquina dividido em setores de 512 bytes. O myFS se registra numa pequena camada de **Sistema de Arquivos Virtual (VFS)**, do mesmo jeito que um kernel de verdade permite vários sistemas de arquivos convivendo. Um simulador interativo no terminal permite criar discos, formatá-los, montá-los e criar, escrever e ler arquivos, tudo byte a byte no disco.

Ele tem tudo o que um sistema de arquivos de verdade precisa: **superbloco**, **tabela de i-nodes**, **bitmap de blocos livres**, **entradas de diretório** e **tabela de arquivos abertos**.

## ✨ Destaques

- 🧱 **Layout real em disco**: superbloco, área de i-nodes, bitmap de blocos e região de dados, todos calculados na formatação.
- 🔏 **Assinatura mágica** (`0x4D594653`, `"MYFS"`): um disco só é montado se realmente contém um sistema myFS.
- 📐 **Tamanho de bloco configurável**: qualquer múltiplo do setor de 512 bytes.
- 🗺️ **Alocação por bitmap**: 1 bit por bloco, o que mantém o controle de espaço livre compacto.
- 🗂️ **256 i-nodes**, com o diretório raiz no i-node 1.
- 📂 **Tabela de arquivos abertos** com até 128 descritores, cada um com seu próprio cursor de leitura/escrita.
- 💽 **Gravação imediata (write-through)**: i-nodes e bitmap vão para o disco assim que mudam, então desmontar nunca perde dados.
- 🔌 **Plugável**: implementa a interface do VFS, então o simulador o chama como qualquer outro driver de sistema de arquivos.

## 🏗️ Arquitetura

```mermaid
flowchart TD
    U["👤 Usuário (terminal interativo)"] --> S["Simulador<br/><code>main.c</code>"]
    S --> V["Sistema de Arquivos Virtual<br/><code>vfs.c</code>"]
    V --> M["⭐ myFS<br/><code>myfs.c</code>"]
    M --> I["Camada de i-nodes<br/><code>inode.c</code>"]
    M --> D["Disco virtual<br/><code>disk.c</code>"]
    I --> D
    D --> F[("imagem de disco<br/><code>*.dsk</code>")]
```

| Arquivo | Papel |
|---------|-------|
| ⭐ `myfs.c` / `myfs.h` | **O sistema de arquivos em si**: formatar, montar, abrir, ler, escrever e fechar, além da alocação de blocos/i-nodes e da tabela de arquivos abertos |
| `vfs.c` / `vfs.h` | Sistema de Arquivos Virtual: encaminha as chamadas ao sistema registrado e gerencia descritores |
| `inode.c` / `inode.h` | Lê, grava e atualiza i-nodes no disco |
| `disk.c` / `disk.h` | Disco virtual: lê e grava setores de 512 bytes num arquivo do host |
| `util.c` / `util.h` | Funções para empacotar e desempacotar inteiros em buffers de bytes |
| `main.c` | Simulador interativo baseado em menus |

## 🗄️ Layout em disco

```
┌──────────┬──────────┬─────────────────┬──────────────────┬─────────────────────────┐
│ setor 0  │ setor 1  │  setores 2–33   │  setores 34 ...  │          ...            │
│Superbloco│ (sem uso)│ I-nodes (256,   │ Bitmap de blocos │     Blocos de dados     │
│          │          │  8 por setor)   │ (1 bit / bloco)  │                         │
└──────────┴──────────┴─────────────────┴──────────────────┴─────────────────────────┘
```

**Superbloco** (setor 0), cada campo com 4 bytes:

| Campo | Significado |
|-------|-------------|
| `magic` | `0x4D594653` ("MYFS") |
| `blockSize` | tamanho do bloco em bytes |
| `sectorsPerBlock` | `blockSize / 512` |
| `numInodes` | 256 |
| `bitmapStart` / `bitmapSectors` | onde fica o bitmap e quantos setores ele ocupa |
| `dataStart` | primeiro setor do bloco de dados 0 |
| `numBlocks` | número total de blocos de dados |

**Entrada de diretório**: 256 bytes, 2 por setor.

```
┌───────────────┬───────────────────────────────────────────┐
│ inumber (4 B) │ nome (252 B, até 251 caracteres + '\0')   │
└───────────────┴───────────────────────────────────────────┘
   inumber = 0 → entrada vazia
```

## 🚀 Como rodar

### Pré-requisitos

- `gcc`
- Linux, macOS ou Windows com **WSL**

### Compilar

```bash
git clone https://github.com/davimoljo/myfs-filesystem.git
cd myfs-filesystem
gcc -Wall -o myfs *.c
```

### Executar

```bash
./myfs              # inicia o simulador
./myfs disco.dsk    # inicia já com um disco existente conectado
```

## 🕹️ Passo a passo

O simulador funciona por menus. Cada opção é escolhida pela letra destacada:

```
MAIN Menu:                                             Disks: 0 / Root Disk: -1
     [D]isk operations
     [F]ile system management
    f[I]le operations
   di[R]ectory operations
     [Q]uit
```

Uma sessão completa, de uma pasta vazia até um arquivo escrito e lido de volta:

| # | Menu | Ação | Entrada |
|---|------|------|---------|
| 1 | **D**isk | **B**uild: criar um disco | arquivo `demo.dsk`, `64` cilindros |
| 2 | **D**isk | **C**onnect: conectar | `demo.dsk` → vira o disco `0` |
| 3 | **F**ile system | **F**ormat: formatar | disco `0`, filesystem ID `1` (myFS), bloco de `8` setores (4 KB) |
| 4 | **F**ile system | **M**ount: montar como raiz | disco `0`, filesystem ID `1` |
| 5 | f**I**le | **O**pen: abrir (cria o arquivo) | `/hello.txt` → FD `1` |
| 6 | f**I**le | **W**rite: escrever | FD `1`, `30` bytes |
| 7 | f**I**le | **C**lose e **O**pen de novo | FD `1`, depois `/hello.txt` |
| 8 | f**I**le | **R**ead: ler | FD `1`, `30` bytes |
| 9 | **F**ile system | **U**nmount: desmontar | |

Saída esperada:

```
-- Building... Disk demo.dsk successfully (re)built
-- Connecting... Disk demo.dsk successfully connected
-- Formatting... Disk 0 successfully formatted.
-- Mounting... Disk 0 successfully mounted as root filesystem.
-- Opening... File /hello.txt successfully opened as FD 1.
-- Writing... File /hello.txt successfully wrote. 30 bytes wrote.
-- Reading... File /hello.txt successfully read. 30 bytes read.
/hello.txt/hello.txt/hello.txt
-- Unmounting... Disk 0 successfully unmounted as root filesystem.
```

> 💡 O simulador preenche os dados escritos repetindo o caminho do arquivo, por isso `/hello.txt` aparece três vezes.

## 🗺️ Roadmap

- [x] Formatação do disco (superbloco, tabela de i-nodes, bitmap, diretório raiz)
- [x] Montagem e desmontagem com verificação de assinatura
- [x] Alocação e liberação de blocos via bitmap
- [x] Abrir (criando o arquivo se ainda não existir), ler, escrever e fechar
- [x] Registro no VFS
- [ ] Operações de diretório: abrir, listar, link, unlink e fechar
- [ ] Diretórios aninhados (hoje os caminhos são resolvidos no diretório raiz)

## 📁 Estrutura do projeto

```
myfs-filesystem/
├── myfs.c / myfs.h     ⭐ implementação do sistema de arquivos
├── vfs.c / vfs.h       camada de sistema de arquivos virtual
├── inode.c / inode.h   persistência de i-nodes
├── disk.c / disk.h     disco virtual (setores de 512 bytes)
├── util.c / util.h     funções de empacotamento de bytes
└── main.c              simulador interativo
```

## 👤 Autor

**Davi Moljo Domingues**: [@davimoljo](https://github.com/davimoljo)

<div align="center">

⭐ Se você achou este projeto interessante, considere deixar uma estrela!

</div>
