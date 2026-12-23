package main

import (
	"bytes"
	"errors"
	"fmt"
	"hash/crc32"
	"io/fs"
	"net"
	"slices"
	"strings"
	"unicode"
	"unicode/utf8"
)

// 目录用两个 4 KiB 扇区轮流提交. 文件按需分配空闲扇区, 同一个文件
// 可以散在不同地方. 改名和删除只改目录, 更新文件先写新副本.
const (
	sectorSize  = 4096
	sectorCount = 768
	fileSize    = (sectorCount - 2) * sectorSize
	dirHeader   = 16
)

type fileInfo struct {
	Name    string
	Length  int
	CRC     uint32
	sectors []uint16
}

type directory struct {
	bank    int
	version uint32
	entries []fileInfo
}

func validName(name string) bool {
	return len(name) <= 200 && utf8.ValidString(name) && name != "." && fs.ValidPath(name) &&
		!strings.Contains(name, "\\") && strings.TrimSpace(name) == name && strings.IndexFunc(name, unicode.IsControl) < 0
}

func (d directory) free() ([]uint16, error) {
	var used [sectorCount]bool
	names := map[string]bool{}
	for _, f := range d.entries {
		if !validName(f.Name) || names[f.Name] || f.Length < 0 || f.Length > fileSize || len(f.sectors) != (f.Length+sectorSize-1)/sectorSize {
			return nil, errors.New("文件路径重复或目录项无效")
		}
		names[f.Name] = true
		for _, s := range f.sectors {
			if s < 2 || s >= sectorCount || used[s] {
				return nil, errors.New("文件扇区越界或重复")
			}
			used[s] = true
		}
	}
	var list []uint16
	for i := uint16(2); i < sectorCount; i++ {
		if !used[i] {
			list = append(list, i)
		}
	}
	return list, nil
}

// 目录以 EFS1 开头, 序号和有效长度也参与校验. 条目中的扇区数由长度推导.
func (d directory) encode() ([]byte, error) {
	if _, e := d.free(); e != nil {
		return nil, e
	}
	v := make([]byte, dirHeader)
	copy(v, "EFS1")
	le.PutUint32(v[8:], d.version)
	for _, f := range d.entries {
		v = le.AppendUint32(v, uint32(f.Length))
		v = le.AppendUint32(v, f.CRC)
		v = append(v, byte(len(f.Name)))
		v = append(v, f.Name...)
		for _, s := range f.sectors {
			v = le.AppendUint16(v, s)
		}
	}
	if len(v) > sectorSize {
		return nil, errors.New("目录已满, 请缩短文件名或删除文件")
	}
	le.PutUint32(v[12:], uint32(len(v)))
	le.PutUint32(v[4:], crc32.ChecksumIEEE(v[8:]))
	return v, nil
}

func decodeDirectory(v []byte) (directory, error) {
	d := directory{entries: []fileInfo{}}
	if len(v) < dirHeader || len(v) > sectorSize || string(v[:4]) != "EFS1" || le.Uint32(v[12:]) != uint32(len(v)) || le.Uint32(v[4:]) != crc32.ChecksumIEEE(v[8:]) {
		return d, errors.New("ESP 目录校验失败")
	}
	d.version = le.Uint32(v[8:])
	for v = v[dirHeader:]; len(v) != 0; {
		if len(v) < 9 {
			return d, badSize
		}
		f := fileInfo{Length: int(le.Uint32(v)), CRC: le.Uint32(v[4:])}
		name := int(v[8])
		v = v[9:]
		if f.Length < 0 || f.Length > fileSize {
			return d, badSize
		}
		count := (f.Length + sectorSize - 1) / sectorSize
		if len(v) < name+2*count {
			return d, badSize
		}
		f.Name = string(v[:name])
		v = v[name:]
		for i := 0; i < count; i++ {
			f.sectors = append(f.sectors, le.Uint16(v))
			v = v[2:]
		}
		d.entries = append(d.entries, f)
	}
	_, err := d.free()
	return d, err
}

type espDisk func(byte, []byte) ([]byte, error)

func (disk espDisk) page(op byte, page int, data []byte) ([]byte, error) {
	return disk(0x5b, append([]byte{op, byte(page >> 8), byte(page)}, data...))
}

func (disk espDisk) read(page int) ([]byte, error) {
	p, e := disk.page(0, page, nil)
	if e == nil && len(p) != 256 {
		return nil, badSize
	}
	return p, e
}

// 通信失败直接返回, 绝不能把一次超时当成某份目录失效.
func (disk espDisk) mount() (directory, error) {
	best := directory{bank: -1, entries: []fileInfo{}}
	blank := true
	for bank := 0; bank < 2; bank++ {
		v, e := disk.read(bank * 16)
		if e != nil {
			return best, e
		}
		if bytes.Equal(v, bytes.Repeat([]byte{255}, 256)) {
			continue
		}
		blank = false
		total := int(le.Uint32(v[12:]))
		if string(v[:4]) != "EFS1" || total < dirHeader || total > sectorSize {
			continue
		}
		for len(v) < total {
			p, e := disk.read(bank*16 + len(v)/256)
			if e != nil {
				return best, e
			}
			v = append(v, p...)
		}
		d, e := decodeDirectory(v[:total])
		if e == nil && (best.bank < 0 || int32(d.version-best.version) > 0) {
			best = d
			best.bank = bank
		}
	}
	if best.bank >= 0 {
		return best, nil
	}
	// 只在首次建盘前检查旧文件头, 防止把旧版的文件误当成空白空间.
	if blank {
		for i := 1; i < 48; i++ {
			p, e := disk.read(i * 256)
			if e != nil {
				return best, e
			}
			if !bytes.Equal(p, bytes.Repeat([]byte{255}, 256)) {
				blank = false
				break
			}
		}
	}
	if !blank {
		return best, errors.New("未找到有效目录, 请检查 ESP 旧文件或分区内容")
	}
	return best, nil
}

func (disk espDisk) write(sector int, data []byte, headerLast bool) error {
	start := sector * 16
	if _, e := disk.page(2, start, nil); e != nil {
		return e
	}
	pages := (len(data) + 255) / 256
	for i := 0; i < pages; i++ {
		page := i
		if headerLast {
			page = (i + 1) % pages
		}
		p := make([]byte, 256)
		copy(p, data[page*256:])
		if _, e := disk.page(1, start+page, p); e != nil {
			return e
		}
		check, e := disk.read(start + page)
		if e != nil {
			return e
		}
		if !bytes.Equal(check, p) {
			return fmt.Errorf("第 %d 页回读校验失败", start+page)
		}
	}
	return nil
}

func (disk espDisk) load(f fileInfo) (any, error) {
	data := make([]byte, 0, f.Length)
	for _, sector := range f.sectors {
		for k := 0; k < 16 && len(data) < f.Length; k++ {
			p, e := disk.read(int(sector)*16 + k)
			if e != nil {
				return nil, e
			}
			data = append(data, p[:min(256, f.Length-len(data))]...)
		}
	}
	if crc32.ChecksumIEEE(data) != f.CRC {
		return nil, errors.New("文件内容校验失败")
	}
	return object{"File": f, "Content": data}, nil
}

func (disk espDisk) files(op string, a labArgs) (any, error) {
	d, e := disk.mount()
	if e != nil {
		return nil, e
	}
	free, _ := d.free()
	if op == "fileList" || op == "fileSystem" {
		slices.SortFunc(d.entries, func(x, y fileInfo) int { return strings.Compare(x.Name, y.Name) })
		if op == "fileList" {
			return d.entries, nil
		}
		v, _ := d.encode()
		return object{"Files": d.entries, "Capacity": fileSize, "Free": len(free) * sectorSize, "DirectoryFree": sectorSize - len(v)}, nil
	}
	if !validName(a.Name) {
		return nil, errors.New("请填相对路径, 最多 200 字节, 例如 bench/test.json")
	}
	i := slices.IndexFunc(d.entries, func(f fileInfo) bool { return f.Name == a.Name })
	if i < 0 && op != "fileSave" {
		return nil, errors.New("文件不存在")
	}
	var result any
	var sectors []uint16
	switch op {
	case "fileLoad":
		return disk.load(d.entries[i])
	case "fileDelete":
		d.entries = slices.Delete(d.entries, i, i+1)
		result = object{"Deleted": a.Name}
	case "fileRename":
		if !validName(a.NewName) {
			return nil, errors.New("新路径无效")
		}
		d.entries[i].Name = a.NewName
		result = d.entries[i]
	case "fileSave":
		if a.Content == nil {
			return nil, errors.New("缺少 Base64 文件内容")
		}
		if i >= 0 && !a.Overwrite {
			return nil, errors.New("路径已存在, 请确认覆盖或另存为新文件")
		}
		if len(a.Content) > len(free)*sectorSize {
			return nil, errors.New("可用空间不足, 覆盖时需要先写完整的新文件")
		}
		sectors = free[:(len(a.Content)+sectorSize-1)/sectorSize]
		f := fileInfo{a.Name, len(a.Content), crc32.ChecksumIEEE(a.Content), sectors}
		if i < 0 {
			d.entries = append(d.entries, f)
		} else {
			d.entries[i] = f
		}
		result = f
	default:
		return nil, errors.New("未知文件操作")
	}
	// 先检查目录能不能装下. 首次分配前留一份空目录, 半途断电也能重新挂载.
	d.version++
	v, e := d.encode()
	if e != nil {
		return nil, e
	}
	if d.bank < 0 {
		empty, _ := directory{}.encode()
		if e = disk.write(0, empty, true); e != nil {
			return nil, e
		}
		d.bank = 0
	}
	for i, s := range sectors {
		chunk := a.Content[i*sectorSize : min(len(a.Content), (i+1)*sectorSize)]
		if e = disk.write(int(s), chunk, false); e != nil {
			return nil, e
		}
	}
	if e = disk.write(1-d.bank, v, true); e != nil {
		return nil, e
	}
	return result, nil
}

func (b board) files(op string, a labArgs) (any, error) {
	// 抽象域套接字只当本机互斥锁. 即使 CLI 和网页分别走串口和 WiFi,
	// 也不会同时分配同一块空闲空间. 进程结束时内核会释放它.
	lock, err := net.ListenUnixgram("unixgram", &net.UnixAddr{Name: "@ra2l1-esp-directory", Net: "unixgram"})
	if err != nil {
		return nil, fmt.Errorf("ESP 文件操作忙, %w", err)
	}
	defer lock.Close()
	return espDisk(b.query).files(op, a)
}
