/*
*  myfs.c - Implementacao do sistema de arquivos MyFS
*
*  Autores: Davi Moljo Domingues, Italo Fagundes Silverio, Ryan Pinto Alvim
*  Projeto: Trabalho Pratico II - Sistemas Operacionais
*  Organizacao: Universidade Federal de Juiz de Fora
*  Departamento: Dep. Ciencia da Computacao
*
*/

#include <stdio.h>
#include <stdlib.h>
#include "myfs.h"
#include "vfs.h"
#include "inode.h"
#include "util.h"

#include <string.h>

/* ============================================================
 * DECISÕES DE PROJETO DO myFS
 *
 * LAYOUT DO DISCO
 *   setor 0       : superbloco
 *   setor 1       : não usado (API fixa i-nodes a partir do setor 2)
 *   setores 2-33  : 256 i-nodes (8 por setor)
 *   setores 34..  : bitmap de blocos (1 bit por bloco, 0 = livre)
 *   depois        : blocos de dados
 *
 * REGRAS
 *   - Endereço de bloco guardado no i-node = setor inicial do bloco
 *     (0 significa "sem bloco" para a API).
 *   - Todo i-node em uso tem pelo menos 1 bloco (arquivo novo e
 *     diretório raiz já nascem com 1 bloco). Assim a API
 *     inodeFindFreeInode funciona corretamente.
 *   - Diretório raiz = i-node 1, tipo FILETYPE_DIR.
 *   - Entrada de diretório = 256 bytes: 4 bytes de inumber +
 *     252 bytes de nome (máx. 251 caracteres + '\0').
 *     2 entradas por setor. inumber 0 = entrada vazia.
 *   - refCount: criar = 1.
 *   - fd = posição na tabela + 1 (VFS começa fds em 1).
 *   - Quem altera um i-node chama inodeSave na hora.
 *   - Funções auxiliares são static; em erro retornam -1 (ou NULL/0 as que retornam ponteiro/endereço).
 *   - Em memória ficam o superbloco e o i-node de cada fd aberto; bitmap é lido/gravado direto.
 * ============================================================ */

#define MYFS_MAGIC         0x4D594653  // "MYFS": assinatura do disco
#define MYFS_NUM_INODES    256
#define MYFS_ROOT_INODE    1
#define MYFS_DIRENTRY_SIZE 256
#define MYFS_MAX_NAME      251
#define MYFS_SUPERBLOCK_SECTOR 0

//Superbloco: copia em memoria do setor 0.
//No disco, cada campo ocupa 4 bytes, gravados nesta mesma ordem.
typedef struct {
	unsigned int magic;           // MYFS_MAGIC se o disco e' do myFS
	unsigned int blockSize;       // tamanho do bloco em bytes
	unsigned int sectorsPerBlock; // blockSize / DISK_SECTORDATASIZE
	unsigned int numInodes;       // MYFS_NUM_INODES
	unsigned int bitmapStart;     // primeiro setor do bitmap
	unsigned int bitmapSectors;   // quantos setores o bitmap ocupa
	unsigned int dataStart;       // primeiro setor do bloco de dados 0
	unsigned int numBlocks;       // total de blocos de dados
} SuperBlock;

//Uma posicao da tabela de arquivos abertos (fd = posicao + 1)
typedef struct {
	int used;              // 0 = livre, 1 = em uso
	int isDir;             // 1 = diretorio (nao usado: OpenDir nao implementado)
	Disk *disk;
	Inode *inode;
	unsigned int cursor;   // posicao atual de leitura/escrita
} FileDesc;

//Declaracoes globais
static SuperBlock sb;             // superbloco do disco montado
static FileDesc fdTable[MAX_FDS]; // tabela de arquivos abertos
static FSInfo myFSInfo;           // registro do myFS no VFS

static int dirFindEntry (Disk *d, Inode *dir, const char *name,
                         unsigned int *outInum,
                         unsigned int *outFoundSec, unsigned int *outFoundOff,
                         unsigned int *outFreeSec, unsigned int *outFreeOff);
static int dirWriteSlot (Disk *d, unsigned int secAddr, unsigned int off,
                         unsigned int inumber, const char *name);

/* ===================== FUNÇÕES AUXILIARES ===================== */

#define BITS_PER_SECTOR (DISK_SECTORDATASIZE * 8)  // 4096 blocos por setor de bitmap

//Grava o superbloco (variavel sb) no setor 0, 4 bytes por campo.
//Retorna 0 se ok ou -1 em erro.
static int sbSave (Disk *d) {
	unsigned char sector[DISK_SECTORDATASIZE];
	memset (sector, 0, DISK_SECTORDATASIZE);
	ul2char (sb.magic,           &sector[0]);
	ul2char (sb.blockSize,       &sector[4]);
	ul2char (sb.sectorsPerBlock, &sector[8]);
	ul2char (sb.numInodes,       &sector[12]);
	ul2char (sb.bitmapStart,     &sector[16]);
	ul2char (sb.bitmapSectors,   &sector[20]);
	ul2char (sb.dataStart,       &sector[24]);
	ul2char (sb.numBlocks,       &sector[28]);
	return diskWriteSector (d, MYFS_SUPERBLOCK_SECTOR, sector);
}

//Le o superbloco do setor 0 para a variavel sb (o inverso de sbSave).
//Retorna 0 se ok ou -1 em erro.
static int sbLoad (Disk *d) {
	unsigned char sector[DISK_SECTORDATASIZE];
	if (diskReadSector (d, MYFS_SUPERBLOCK_SECTOR, sector) < 0) return -1;
	char2ul (&sector[0],  &sb.magic);
	char2ul (&sector[4],  &sb.blockSize);
	char2ul (&sector[8],  &sb.sectorsPerBlock);
	char2ul (&sector[12], &sb.numInodes);
	char2ul (&sector[16], &sb.bitmapStart);
	char2ul (&sector[20], &sb.bitmapSectors);
	char2ul (&sector[24], &sb.dataStart);
	char2ul (&sector[28], &sb.numBlocks);
	return 0;
}

//Grava zeros em todos os setores de um bloco. Retorna 0 ou -1.
static int zeroBlock (Disk *d, unsigned int blockAddr) {
	unsigned char zeros[DISK_SECTORDATASIZE];
	memset (zeros, 0, DISK_SECTORDATASIZE);
	for (unsigned int i = 0; i < sb.sectorsPerBlock; i++)
		if (diskWriteSector (d, blockAddr + i, zeros) < 0) return -1;
	return 0;
}

//Aloca um bloco livre: procura o primeiro bit 0 no bitmap, marca como 1
//e zera o bloco. Retorna o setor inicial do bloco ou -1 (disco cheio ou erro).
static int allocBlock (Disk *d) {
	unsigned char sector[DISK_SECTORDATASIZE];
	for (unsigned int n = 0; n < sb.numBlocks; n++) {
		unsigned int s    = n / BITS_PER_SECTOR;           // setor do bitmap
		unsigned int byte = (n / 8) % DISK_SECTORDATASIZE; // byte no setor
		unsigned int bit  = n % 8;                         // bit no byte

		if (n % BITS_PER_SECTOR == 0)  // comecou um setor novo do bitmap
			if (diskReadSector (d, sb.bitmapStart + s, sector) < 0) return -1;

		if ((sector[byte] & (1 << bit)) == 0) {            // bloco livre?
			sector[byte] |= (1 << bit);                    // marca ocupado
			if (diskWriteSector (d, sb.bitmapStart + s, sector) < 0) return -1;
			unsigned int addr = sb.dataStart + n * sb.sectorsPerBlock;
			if (zeroBlock (d, addr) < 0) return -1;
			return addr;
		}
	}
	return -1;
}

//Libera um bloco: zera seu bit no bitmap. Recebe o setor inicial do
//bloco (o mesmo valor que allocBlock retornou). Retorna 0 ou -1.
static int freeBlock (Disk *d, unsigned int blockAddr) {
	unsigned char sector[DISK_SECTORDATASIZE];
	if (blockAddr < sb.dataStart) return -1;
	unsigned int n = (blockAddr - sb.dataStart) / sb.sectorsPerBlock;
	if (n >= sb.numBlocks) return -1;

	unsigned int s    = n / BITS_PER_SECTOR;
	unsigned int byte = (n / 8) % DISK_SECTORDATASIZE;
	unsigned int bit  = n % 8;

	if (diskReadSector (d, sb.bitmapStart + s, sector) < 0) return -1;
	sector[byte] &= ~(1 << bit);                           // marca livre
	return diskWriteSector (d, sb.bitmapStart + s, sector);
}

//Retorna o endereco do bloco blockNum do i-node, ou 0 se o i-node nao
//tiver esse bloco. Evita o crash do inodeGetBlockAddr quando blockNum
//passa do fim da cadeia de extensoes.
static unsigned int getBlockAddrSafe (Disk *d, Inode *i, unsigned int blockNum) {
        unsigned int cap  = inodeNumBlockAddresses ();       // 8 no i-node principal
        unsigned int next = inodeGetNextNumber (i);
        while (blockNum >= cap && next != 0) {
                cap += inodeNumBlockAddresses () + 6;             // +14 por extensao
                Inode *ext = inodeLoad (next, d);
                if (ext == NULL) return 0;
                next = inodeGetNextNumber (ext);
                free (ext);
        }
        if (blockNum >= cap) return 0;
        return inodeGetBlockAddr (i, blockNum);
}

//Retorna o numero de um i-node livre (2 a MYFS_NUM_INODES) ou -1 se nao
//houver. Usa a funcao da API. Pela regra do grupo, quem chama deve logo
//adicionar um bloco ao i-node, senao ele continua parecendo livre.
static int allocInode (Disk *d) {
	unsigned int n = inodeFindFreeInode (MYFS_ROOT_INODE + 1, d);
	if (n == 0 || n > sb.numInodes) return -1;
	return n;
}

//Acha uma posicao livre na tabela de arquivos abertos.
//Retorna o fd (posicao + 1) ou -1 se a tabela estiver cheia.
static int getFreeFd (void) {
	for (int i = 0; i < MAX_FDS; i++)
		if (!fdTable[i].used) return i + 1;
	return -1;
}

//Retorna a posicao da tabela correspondente a um fd, ou NULL se o fd
//for invalido ou nao estiver aberto. Use em todas as funcoes que recebem fd.
static FileDesc* getFd (int fd) {
	if (fd < 1 || fd > MAX_FDS) return NULL;
	if (!fdTable[fd - 1].used) return NULL;
	return &fdTable[fd - 1];
}

//Fecha um fd: salva o i-node, marca a posicao como livre e libera o i-node
//se nenhum outro fd estiver apontando para ele.
//isDir diz se esperamos um diretorio (1) ou arquivo (0). Retorna 0 ou -1.
static int closeFd (int fd, int isDir) {
	FileDesc *f = getFd (fd);
	if (f == NULL || f->isDir != isDir) return -1;
	Inode *in = f->inode;
	inodeSave (in);
	f->used = 0;
	f->inode = NULL;
	for (int i = 0; i < MAX_FDS; i++) {
		if (fdTable[i].used && fdTable[i].inode == in)
			return 0;
	}
	free (in);
	return 0;
}

//Funcao para verificacao se o sistema de arquivos está ocioso, ou seja,
//se nao ha quisquer descritores de arquivos em uso atualmente. Retorna
//um positivo se ocioso ou, caso contrario, 0.
int myFSIsIdle (Disk *d) {
	for (int i = 0; i < MAX_FDS; i++)
		if (fdTable[i].used && fdTable[i].disk == d)
			return 0;   // ha arquivo/diretorio aberto neste disco
	return 1;           // ocioso
}

//Funcao para formatacao de um disco com o novo sistema de arquivos
//com tamanho de blocos igual a blockSize. Retorna o numero total de
//blocos disponiveis no disco, se formatado com sucesso. Caso contrario,
//retorna -1.
int myFSFormat (Disk *d, unsigned int blockSize) {
	if (blockSize == 0 || blockSize % DISK_SECTORDATASIZE != 0) return -1;

	// 1. Calcular o layout e preencher o superbloco em memoria
	unsigned int totalSectors = diskGetNumSectors (d);
	unsigned int inodeSectors = MYFS_NUM_INODES / inodeNumInodesPerSector (); // 32

	sb.magic           = MYFS_MAGIC;
	sb.blockSize       = blockSize;
	sb.sectorsPerBlock = blockSize / DISK_SECTORDATASIZE;
	sb.numInodes       = MYFS_NUM_INODES;
	sb.bitmapStart     = inodeAreaBeginSector () + inodeSectors;          // 34

	// Bitmap com tamanho para o maximo de blocos que caberiam no disco
	// inteiro (arredondado para cima). Sobra um pouco, mas nunca falta.
	unsigned int maxBlocks = totalSectors / sb.sectorsPerBlock;
	// divisao arredondando para cima: 4097 blocos precisam de 2 setores
	sb.bitmapSectors = (maxBlocks + BITS_PER_SECTOR - 1) / BITS_PER_SECTOR;

	sb.dataStart = sb.bitmapStart + sb.bitmapSectors;
	if (sb.dataStart + sb.sectorsPerBlock > totalSectors) return -1; // disco pequeno
	sb.numBlocks = (totalSectors - sb.dataStart) / sb.sectorsPerBlock;

	// 2. Gravar o superbloco no setor 0
	if (sbSave (d) < 0) return -1;

	// 3. Zerar o bitmap: todos os blocos comecam livres
	unsigned char zeros[DISK_SECTORDATASIZE];
	memset (zeros, 0, DISK_SECTORDATASIZE);
	for (unsigned int i = 0; i < sb.bitmapSectors; i++)
		if (diskWriteSector (d, sb.bitmapStart + i, zeros) < 0) return -1;

	// 4. Criar os i-nodes vazios, numerados de 1 a MYFS_NUM_INODES
	for (unsigned int i = 1; i <= MYFS_NUM_INODES; i++) {
		Inode *inode = inodeCreate (i, d);
		if (inode == NULL) return -1;
		free (inode);
	}

	// 5. Diretorio raiz: i-node 1, tipo diretorio, ja com 1 bloco
	Inode *root = inodeLoad (MYFS_ROOT_INODE, d);
	if (root == NULL) return -1;
	inodeSetFileType (root, FILETYPE_DIR);
	inodeSetRefCount (root, 1);
	int block = allocBlock (d);
	if (block == -1) {
		free (root);
		return -1;
	}
	if (inodeAddBlock (root, block) < 0) {   // AddBlock ja salva o i-node
		free (root);
		return -1;
	}
	free (root);

	// 6. Blocos disponiveis = total - 1 (o do diretorio raiz)
	return sb.numBlocks - 1;
}

//Funcao para montagem/desmontagem do sistema de arquivos, se possível.
//Na montagem (x=1) e' a chance de se fazer inicializacoes, como carregar
//o superbloco na memoria. Na desmontagem (x=0), quaisquer dados pendentes
//de gravacao devem ser persistidos no disco. Retorna um positivo se a
//montagem ou desmontagem foi bem sucedida ou, caso contrario, 0.
int myFSxMount (Disk *d, int x) {
	if (x == 1) {                         // MONTAR
		if (sbLoad (d) < 0) return 0;
		if (sb.magic != MYFS_MAGIC) return 0; // disco nao e' do myFS
		return 1;
	}
	if (x == 0) {                         // DESMONTAR
		// Nada pendente: superbloco nao muda e o bitmap e' gravado na hora
		return 1;
	}
	return 0;
}

//Funcao para abertura de um arquivo, a partir do caminho especificado
//em path, no disco montado especificado em d, no modo Read/Write,
//criando o arquivo se nao existir. Retorna um descritor de arquivo,
//em caso de sucesso. Retorna -1, caso contrario.
//Como só existe o diretório raiz, usa apenas o nome após a última '/'.
int myFSOpen (Disk *d, const char *path) {
    if (d == NULL || path == NULL || path[0] != '/')
        return -1;

    const char *name = strrchr (path, '/') + 1;
    if (name[0] == '\0' || strlen (name) > MYFS_MAX_NAME)
        return -1;

    int fd = getFreeFd ();
    if (fd < 0)
        return -1;

    Inode *root = inodeLoad (MYFS_ROOT_INODE, d);
    if (root == NULL || inodeGetFileType (root) != FILETYPE_DIR) {
        free (root);
        return -1;
    }

    unsigned int inumber = 0;
    unsigned int freeSec = 0;
    unsigned int freeOff = 0;

    int found = dirFindEntry (d, root, name, &inumber,
                              NULL, NULL, &freeSec, &freeOff);

    if (found < 0) {
        free (root);
        return -1;
    }

    Inode *file = NULL;

    if (found == 1) {
        for (int i = 0; i < MAX_FDS; i++) {
            if (fdTable[i].used && fdTable[i].disk == d &&
                inodeGetNumber (fdTable[i].inode) == inumber) {
                file = fdTable[i].inode;
                break;
            }
        }
        if (file == NULL) {
            file = inodeLoad (inumber, d);
            if (file == NULL ||
                inodeGetFileType (file) != FILETYPE_REGULAR ||
                inodeGetBlockAddr (file, 0) == 0) {
                free (file);
                free (root);
                return -1;
            }
        }
    } else {
        int newInum = allocInode (d);
        int newBlock = (newInum > 0) ? allocBlock (d) : -1;

        if (newInum < 0 || newBlock < 0) {
            if (newBlock >= 0)
                freeBlock (d, (unsigned int)newBlock);
            free (root);
            return -1;
        }

        file = inodeLoad ((unsigned int)newInum, d);

        if (file == NULL) {
            freeBlock (d, (unsigned int)newBlock);
            free (root);
            return -1;
        }

        inodeSetFileType (file, FILETYPE_REGULAR);
        inodeSetFileSize (file, 0);
        inodeSetRefCount (file, 1);

        if (inodeAddBlock (file, (unsigned int)newBlock) < 0) {
            freeBlock (d, (unsigned int)newBlock);
            inodeClear (file);
            free (file);
            free (root);
            return -1;
        }

        // Se o diretório não tiver slot vazio, aloca mais um bloco.
        if (freeSec == 0) {
            int dirBlock = allocBlock (d);

            if (dirBlock < 0 ||
                inodeAddBlock (root, (unsigned int)dirBlock) < 0) {
                if (dirBlock >= 0)
                    freeBlock (d, (unsigned int)dirBlock);
                freeBlock (d, (unsigned int)newBlock);
                inodeClear (file);
                free (file);
                free (root);
                return -1;
            }

            freeSec = (unsigned int)dirBlock;
            freeOff = 0;
        }

        if (dirWriteSlot (d, freeSec, freeOff,
                          (unsigned int)newInum, name) < 0) {
            freeBlock (d, (unsigned int)newBlock);
            inodeClear (file);
            free (file);
            free (root);
            return -1;
        }

        inumber = (unsigned int)newInum;
    }

    fdTable[fd - 1].used   = 1;
    fdTable[fd - 1].isDir  = 0;
    fdTable[fd - 1].disk   = d;
    fdTable[fd - 1].inode  = file;
    fdTable[fd - 1].cursor = 0;

    free (root);
    return fd;
}


//Funcao para a leitura de um arquivo, a partir de um descritor de arquivo
//existente. Os dados devem ser lidos a partir da posicao atual do cursor
//e copiados para buf. Terao tamanho maximo de nbytes. Ao fim, o cursor
//deve ter posicao atualizada para que a proxima operacao ocorra a partir
//do próximo byte apos o ultimo lido. Retorna o numero de bytes
//efetivamente lidos em caso de sucesso ou -1, caso contrario.
int myFSRead (int fd, char *buf, unsigned int nbytes) {
	FileDesc *f = getFd (fd);
	if (f == NULL || f->isDir || buf == NULL)
		return -1;

	if (nbytes == 0)
		return 0;

	unsigned int fileSize = inodeGetFileSize (f->inode);
	if (f->cursor >= fileSize)
		return 0;

	unsigned int toRead = nbytes;
	if (toRead > fileSize - f->cursor)
		toRead = fileSize - f->cursor;

	unsigned int readTotal = 0;

	while (readTotal < toRead) {
		unsigned int blockNum = f->cursor / sb.blockSize;
		unsigned int offsetInBlock = f->cursor % sb.blockSize;
		unsigned int sectorInBlock = offsetInBlock / DISK_SECTORDATASIZE;
		unsigned int offsetInSector = offsetInBlock % DISK_SECTORDATASIZE;


		 unsigned int blockAddr = getBlockAddrSafe (f->disk, f->inode, blockNum);
		if (blockAddr == 0)
			break;

		unsigned char sector[DISK_SECTORDATASIZE];
		if (diskReadSector (f->disk, blockAddr + sectorInBlock, sector) < 0)
			return -1;

		unsigned int copySize = toRead - readTotal;
		if (copySize > DISK_SECTORDATASIZE - offsetInSector)
			copySize = DISK_SECTORDATASIZE - offsetInSector;
		if (copySize > sb.blockSize - offsetInBlock)
			copySize = sb.blockSize - offsetInBlock;

		memcpy (buf + readTotal, sector + offsetInSector, copySize);
		readTotal += copySize;
		f->cursor += copySize;
	}

	return (int)readTotal;
}

//Funcao para a escrita de um arquivo, a partir de um descritor de arquivo
//existente. Os dados de buf sao copiados para o disco a partir da posição
//atual do cursor e terao tamanho maximo de nbytes. Ao fim, o cursor deve
//ter posicao atualizada para que a proxima operacao ocorra a partir do
//proximo byte apos o ultimo escrito. Retorna o numero de bytes
//efetivamente escritos em caso de sucesso ou -1, caso contrario
int myFSWrite (int fd, const char *buf, unsigned int nbytes) {
	FileDesc *f = getFd (fd);
	if (f == NULL || f->isDir || buf == NULL)
		return -1;

	if (nbytes == 0)
		return 0;

	unsigned int written = 0;

	while (written < nbytes) {
		unsigned int blockNum = f->cursor / sb.blockSize;
		unsigned int offsetInBlock = f->cursor % sb.blockSize;
		unsigned int sectorInBlock = offsetInBlock / DISK_SECTORDATASIZE;
		unsigned int offsetInSector = offsetInBlock % DISK_SECTORDATASIZE;

		unsigned int blockAddr = getBlockAddrSafe (f->disk, f->inode, blockNum);

		if (blockAddr == 0) {
			int newBlock = allocBlock (f->disk);
			if (newBlock < 0)
				break;

			if (inodeAddBlock (f->inode, (unsigned int)newBlock) < 0) {
				freeBlock (f->disk, (unsigned int)newBlock);
				break;
			}

			blockAddr = (unsigned int)newBlock;
		}

		unsigned char sector[DISK_SECTORDATASIZE];
		if (diskReadSector (f->disk, blockAddr + sectorInBlock, sector) < 0)
			return -1;

		unsigned int copySize = nbytes - written;
		if (copySize > DISK_SECTORDATASIZE - offsetInSector)
			copySize = DISK_SECTORDATASIZE - offsetInSector;
		if (copySize > sb.blockSize - offsetInBlock)
			copySize = sb.blockSize - offsetInBlock;

		memcpy (sector + offsetInSector, buf + written, copySize);

		if (diskWriteSector (f->disk, blockAddr + sectorInBlock, sector) < 0)
			return -1;

		written += copySize;
		f->cursor += copySize;
	}

	if (written == 0 && nbytes != 0)
		return -1;

	unsigned int fileSize = inodeGetFileSize (f->inode);
	if (f->cursor > fileSize)
		inodeSetFileSize (f->inode, f->cursor);

	if (inodeSave (f->inode) < 0)
		return -1;

	return (int)written;
}

//Funcao para fechar um arquivo, a partir de um descritor de arquivo
//existente. Retorna 0 caso bem sucedido, ou -1 caso contrario
int myFSClose (int fd) {
	return closeFd (fd, 0);
}

//Procura uma entrada com `name` no diretorio `dir`.
//Se encontrar, grava o inumber em *outInum, o slot em *outFoundSec/*outFoundOff
//(se nao-nulos) e retorna 1.
//Se nao encontrar, retorna 0 (e, se outFreeSec/outFreeOff forem nao-nulos,
//devolve neles o primeiro slot vazio encontrado, ou *outFreeSec = 0 se cheio).
//Retorna -1 em erro de leitura.
static int dirFindEntry (Disk *d, Inode *dir, const char *name,
                         unsigned int *outInum,
                         unsigned int *outFoundSec, unsigned int *outFoundOff,
                         unsigned int *outFreeSec, unsigned int *outFreeOff) {
	if (outFoundSec) *outFoundSec = 0;
	if (outFoundOff) *outFoundOff = 0;
	if (outFreeSec)  *outFreeSec  = 0;
	if (outFreeOff)  *outFreeOff  = 0;

	unsigned char sector[DISK_SECTORDATASIZE];
	for (unsigned int blockNum = 0; ; blockNum++) {
		unsigned int blockAddr = getBlockAddrSafe (d, dir, blockNum);
		if (blockAddr == 0)
			break;

		for (unsigned int s = 0; s < sb.sectorsPerBlock; s++) {
			unsigned int secAddr = blockAddr + s;
			if (diskReadSector (d, secAddr, sector) < 0)
				return -1;

			for (unsigned int off = 0; off < DISK_SECTORDATASIZE; off += MYFS_DIRENTRY_SIZE) {
				unsigned int entryInum;
				char2ul (&sector[off], &entryInum);

				if (entryInum == 0) {
					if (outFreeSec && *outFreeSec == 0) {
						*outFreeSec = secAddr;
						*outFreeOff = off;
					}
					continue;
				}
				if (strcmp ((char *)&sector[off + 4], name) == 0) {
					if (outInum)     *outInum     = entryInum;
					if (outFoundSec) *outFoundSec = secAddr;
					if (outFoundOff) *outFoundOff = off;
					return 1;
				}
			}
		}
	}
	return 0;
}

//Grava uma entrada (inumber, name) na posicao (secAddr, off) do disco.
//inumber 0 apaga a entrada. Retorna 0 ou -1.
static int dirWriteSlot (Disk *d, unsigned int secAddr, unsigned int off,
                         unsigned int inumber, const char *name) {
	unsigned char sector[DISK_SECTORDATASIZE];
	if (diskReadSector (d, secAddr, sector) < 0)
		return -1;

	memset (&sector[off], 0, MYFS_DIRENTRY_SIZE);
	ul2char (inumber, &sector[off]);
	if (inumber != 0 && name != NULL) {
		strncpy ((char *)&sector[off + 4], name, MYFS_MAX_NAME);
		sector[off + 4 + MYFS_MAX_NAME] = '\0';
	}
	return diskWriteSector (d, secAddr, sector);
}

//Funcao para abertura de um diretorio, a partir do caminho
//especificado em path, no disco indicado por d, no modo Read/Write,
//criando o diretorio se nao existir. Retorna um descritor de arquivo,
//em caso de sucesso. Retorna -1, caso contrario.
int myFSOpenDir (Disk *d, const char *path) {
	return -1;
}

//Funcao para a leitura de um diretorio, identificado por um descritor
//de arquivo existente. Os dados lidos correspondem a uma entrada de
//diretorio na posicao atual do cursor no diretorio. O nome da entrada
//e' copiado para filename, como uma string terminada em \0 (max 255+1).
//O numero do inode correspondente 'a entrada e' copiado para inumber.
//Retorna 1 se uma entrada foi lida, 0 se fim de diretorio ou -1 caso
//mal sucedido
int myFSReadDir (int fd, char *filename, unsigned int *inumber) {
	return -1;
}

//Funcao para adicionar uma entrada a um diretorio, identificado por um
//descritor de arquivo existente. A nova entrada tera' o nome indicado
//por filename e apontara' para o numero de i-node indicado por inumber.
//Retorna 0 caso bem sucedido, ou -1 caso contrario.
int myFSLink (int fd, const char *filename, unsigned int inumber) {
	return -1;
}

//Funcao para remover uma entrada existente em um diretorio, 
//identificado por um descritor de arquivo existente. A entrada e'
//identificada pelo nome indicado em filename. Retorna 0 caso bem
//sucedido, ou -1 caso contrario.
int myFSUnlink (int fd, const char *filename) {
	return -1;
}

//Funcao para fechar um diretorio, identificado por um descritor de
//arquivo existente. Retorna 0 caso bem sucedido, ou -1 caso contrario.	
int myFSCloseDir (int fd) {
	return -1;
}

//Funcao para instalar seu sistema de arquivos no S.O., registrando-o junto
//ao virtual FS (vfs). Retorna 0 se registrado com sucesso ou -1 caso contrario.

int installMyFS (void) {
	myFSInfo.fsid = 1;            // ID do myFS no VFS (usado ao formatar/montar no simulador)
	myFSInfo.fsname = "myFS";
	myFSInfo.isidleFn   = myFSIsIdle;
	myFSInfo.formatFn   = myFSFormat;
	myFSInfo.xMountFn   = myFSxMount;
	myFSInfo.openFn     = myFSOpen;
	myFSInfo.readFn     = myFSRead;
	myFSInfo.writeFn    = myFSWrite;
	myFSInfo.closeFn    = myFSClose;
	myFSInfo.opendirFn  = myFSOpenDir;
	myFSInfo.readdirFn  = myFSReadDir;
	myFSInfo.linkFn     = myFSLink;
	myFSInfo.unlinkFn   = myFSUnlink;
	myFSInfo.closedirFn = myFSCloseDir;

	return vfsRegisterFS(&myFSInfo);   // 0 = sucesso, -1 = erro
}
