/*
 * Copyright 2003-2013, Axel Dörfler, axeld@pinc-software.de.
 * Copyright 2011, Rene Gollent, rene@gollent.com.
 * Copyright 2013-2014, Ingo Weinhold, ingo_weinhold@gmx.de.
 * Distributed under the terms of the MIT License.
 */


#include "menu.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <strings.h>
#include <unistd.h>

#include <algorithm>

#include <OS.h>
#include <drivers/driver_settings.h>

#include <AutoDeleter.h>
#include <boot/loader_state.h>
#include <boot/menu.h>
#include <boot/other_systems.h>
#include <boot/PathBlocklist.h>
#include <boot/stage2.h>
#include <boot/vfs.h>
#include <boot/platform.h>
#include <boot/platform/generic/text_console.h>
#include <boot/stdio.h>
#include <distro_name.h>
#include <safemode.h>
#include <util/ring_buffer.h>
#include <util/SinglyLinkedList.h>

#include "kernel_debug_config.h"

#include "load_driver_settings.h"
#include "loader.h"
#include "package_support.h"
#include "pager.h"
#include "RootFileSystem.h"


//#define TRACE_MENU
#ifdef TRACE_MENU
#	define TRACE(x) dprintf x
#else
#	define TRACE(x) ;
#endif


// only set while in user_menu()
static Menu* sMainMenu = NULL;
static Menu* sBlocklistRootMenu = NULL;
static BootVolume* sBootVolume = NULL;
static PathBlocklist* sPathBlocklist;


MenuItem::MenuItem(const char *label, Menu *subMenu)
	:
	fLabel(strdup(label)),
	fTarget(NULL),
	fIsMarked(false),
	fIsSelected(false),
	fIsEnabled(true),
	fType(MENU_ITEM_STANDARD),
	fMenu(NULL),
	fSubMenu(NULL),
	fData(NULL),
	fHelpText(NULL),
	fShortcut(0),
	fKeepsMenuOpen(false)
{
	SetSubmenu(subMenu);
}


MenuItem::~MenuItem()
{
	delete fSubMenu;
	free(const_cast<char *>(fLabel));
}


void
MenuItem::SetTarget(menu_item_hook target)
{
	fTarget = target;
}


/**	Marks or unmarks a menu item. A marked menu item usually gets a visual
 *	clue like a checkmark that distinguishes it from others.
 *	For menus of type CHOICE_MENU, there can only be one marked item - the
 *	chosen one.
 */

void
MenuItem::SetMarked(bool marked)
{
	if (marked && fMenu != NULL && fMenu->Type() == CHOICE_MENU) {
		// always set choice text of parent if we were marked
		fMenu->SetChoiceText(Label());
	}

	if (fIsMarked == marked)
		return;

	if (marked && fMenu != NULL && fMenu->Type() == CHOICE_MENU) {
		// unmark previous item
		MenuItem *markedItem = fMenu->FindMarked();
		if (markedItem != NULL)
			markedItem->SetMarked(false);
	}

	fIsMarked = marked;

	if (fMenu != NULL)
		fMenu->Draw(this);
}


void
MenuItem::Select(bool selected)
{
	if (fIsSelected == selected)
		return;

	if (selected && fMenu != NULL) {
		// unselect previous item
		MenuItem *selectedItem = fMenu->FindSelected();
		if (selectedItem != NULL)
			selectedItem->Select(false);
	}

	fIsSelected = selected;

	if (fMenu != NULL)
		fMenu->Draw(this);
}


void
MenuItem::SetType(menu_item_type type)
{
	fType = type;
}


void
MenuItem::SetEnabled(bool enabled)
{
	if (fIsEnabled == enabled)
		return;

	fIsEnabled = enabled;

	if (fMenu != NULL)
		fMenu->Draw(this);
}


void
MenuItem::SetData(const void *data)
{
	fData = data;
}


/*!	This sets a help text that is shown when the item is
	selected.
	Note, unlike the label, the string is not copied, it's
	just referenced and has to stay valid as long as the
	item's menu is being used.
*/
void
MenuItem::SetHelpText(const char* text)
{
	fHelpText = text;
}


void
MenuItem::SetShortcut(char key)
{
	fShortcut = key;
}


void
MenuItem::SetLabel(const char* label)
{
	if (char* newLabel = strdup(label)) {
		free(const_cast<char*>(fLabel));
		fLabel = newLabel;
	}
}


void
MenuItem::SetSubmenu(Menu* subMenu)
{
	fSubMenu = subMenu;

	if (fSubMenu != NULL)
		fSubMenu->fSuperItem = this;
}


void
MenuItem::SetMenu(Menu* menu)
{
	fMenu = menu;
}


//	#pragma mark -


Menu::Menu(menu_type type, const char* title)
	:
	fTitle(title),
	fChoiceText(NULL),
	fCount(0),
	fIsHidden(true),
	fType(type),
	fSuperItem(NULL),
	fShortcuts(NULL),
	fTimeout(0),
	fDefaultItem(NULL),
	fIdleHook(NULL)
{
}


Menu::~Menu()
{
	// take all remaining items with us

	MenuItem *item;
	while ((item = fItems.Head()) != NULL) {
		fItems.Remove(item);
		delete item;
	}
}


void
Menu::Entered()
{
}


void
Menu::Exited()
{
}


MenuItem*
Menu::ItemAt(int32 index)
{
	if (index < 0 || index >= fCount)
		return NULL;

	MenuItemIterator iterator = ItemIterator();
	MenuItem *item;

	while ((item = iterator.Next()) != NULL) {
		if (index-- == 0)
			return item;
	}

	return NULL;
}


int32
Menu::IndexOf(MenuItem* searchedItem)
{
	int32 index = 0;

	MenuItemIterator iterator = ItemIterator();
	while (MenuItem* item = iterator.Next()) {
		if (item == searchedItem)
			return index;

		index++;
	}

	return -1;
}


int32
Menu::CountItems() const
{
	return fCount;
}


MenuItem*
Menu::FindItem(const char* label)
{
	MenuItemIterator iterator = ItemIterator();
	while (MenuItem* item = iterator.Next()) {
		if (item->Label() != NULL && !strcmp(item->Label(), label))
			return item;
	}

	return NULL;
}


MenuItem*
Menu::FindMarked()
{
	MenuItemIterator iterator = ItemIterator();
	while (MenuItem* item = iterator.Next()) {
		if (item->IsMarked())
			return item;
	}

	return NULL;
}


MenuItem*
Menu::FindSelected(int32* _index)
{
	int32 index = 0;

	MenuItemIterator iterator = ItemIterator();
	while (MenuItem* item = iterator.Next()) {
		if (item->IsSelected()) {
			if (_index != NULL)
				*_index = index;
			return item;
		}

		index++;
	}

	return NULL;
}


void
Menu::AddItem(MenuItem* item)
{
	item->fMenu = this;
	fItems.Add(item);
	fCount++;
}


/*!	Inserts \a item in front of \a before, or at the end if \a before is
	NULL or not in this menu.
*/
void
Menu::InsertItem(MenuItem* item, MenuItem* before)
{
	if (before == NULL || before->fMenu != this) {
		AddItem(item);
		return;
	}

	item->fMenu = this;
	fItems.InsertBefore(before, item);
	fCount++;
}


status_t
Menu::AddSeparatorItem()
{
	MenuItem* item = new(std::nothrow) MenuItem();
	if (item == NULL)
		return B_NO_MEMORY;

	item->SetType(MENU_ITEM_SEPARATOR);

	AddItem(item);
	return B_OK;
}


MenuItem*
Menu::RemoveItemAt(int32 index)
{
	if (index < 0 || index >= fCount)
		return NULL;

	MenuItemIterator iterator = ItemIterator();
	while (MenuItem* item = iterator.Next()) {
		if (index-- == 0) {
			RemoveItem(item);
			return item;
		}
	}

	return NULL;
}


void
Menu::RemoveItem(MenuItem* item)
{
	item->fMenu = NULL;
	fItems.Remove(item);
	fCount--;
}


void
Menu::AddShortcut(char key, shortcut_hook function)
{
	Menu::shortcut* shortcut = new(std::nothrow) Menu::shortcut;
	if (shortcut == NULL)
		return;

	shortcut->key = key;
	shortcut->function = function;

	shortcut->next = fShortcuts;
	fShortcuts = shortcut;
}


shortcut_hook
Menu::FindShortcut(char key) const
{
	if (key == 0)
		return NULL;

	const Menu::shortcut* shortcut = fShortcuts;
	while (shortcut != NULL) {
		if (shortcut->key == key)
			return shortcut->function;

		shortcut = shortcut->next;
	}

	Menu *superMenu = Supermenu();

	if (superMenu != NULL)
		return superMenu->FindShortcut(key);

	return NULL;
}


MenuItem*
Menu::FindItemByShortcut(char key)
{
	if (key == 0)
		return NULL;

	MenuItemList::Iterator iterator = ItemIterator();
	while (MenuItem* item = iterator.Next()) {
		if (item->Shortcut() == key)
			return item;
	}

	Menu *superMenu = Supermenu();

	if (superMenu != NULL)
		return superMenu->FindItemByShortcut(key);

	return NULL;
}


void
Menu::SortItems(bool (*less)(const MenuItem*, const MenuItem*))
{
	fItems.Sort(less);
}


void
Menu::SetTimeout(bigtime_t timeout, MenuItem* defaultItem)
{
	fTimeout = defaultItem != NULL ? timeout : 0;
	fDefaultItem = defaultItem;
}


void
Menu::Run()
{
	platform_run_menu(this);
}


void
Menu::Draw(MenuItem* item)
{
	if (!IsHidden())
		platform_update_menu_item(this, item);
}


//	#pragma mark -


static const char*
size_to_string(off_t size, char* buffer, size_t bufferSize)
{
	static const char* const kPrefixes[] = { "K", "M", "G", "T", "P", NULL };
	int32 nextIndex = 0;
	int32 remainder = 0;
	while (size >= 1024 && kPrefixes[nextIndex] != NULL) {
		remainder = size % 1024;
		size /= 1024;
		nextIndex++;

		if (size < 1024) {
			// Compute the decimal remainder and make sure we have at most
			// 3 decimal places (or 4 for 1000 <= size <= 1023).
			int32 factor;
			if (size >= 100)
				factor = 100;
			else if (size >= 10)
				factor = 10;
			else
				factor = 1;

			remainder = (remainder * 1000 + 5 * factor) / 1024;

			if (remainder >= 1000) {
				size++;
				remainder = 0;
			} else
				remainder /= 10 * factor;
		} else
			size += (remainder + 512) / 1024;
	}

	if (remainder == 0) {
		snprintf(buffer, bufferSize, "%" B_PRIdOFF, size);
	} else {
		snprintf(buffer, bufferSize, "%" B_PRIdOFF ".%" B_PRId32, size,
			remainder);
	}

	size_t length = strlen(buffer);
	snprintf(buffer + length, bufferSize - length, " %sB",
		nextIndex == 0 ? "" : kPrefixes[nextIndex - 1]);

	return buffer;
}


// #pragma mark - blocklist menu


class BlocklistMenuItem : public MenuItem {
public:
	BlocklistMenuItem(char* label, Node* node, Menu* subMenu)
		:
		MenuItem(label, subMenu),
		fNode(node),
		fSubMenu(subMenu)
	{
		fNode->Acquire();
		SetType(MENU_ITEM_MARKABLE);
	}

	~BlocklistMenuItem()
	{
		fNode->Release();

		// make sure the submenu is destroyed
		SetSubmenu(fSubMenu);
	}

	bool IsDirectoryItem() const
	{
		return fNode->Type() == S_IFDIR;
	}

	bool GetPath(BlockedPath& _path) const
	{
		Menu* menu = Supermenu();
		if (menu != NULL && menu != sBlocklistRootMenu
			&& menu->Superitem() != NULL) {
			return static_cast<BlocklistMenuItem*>(menu->Superitem())
					->GetPath(_path)
				&& _path.Append(Label());
		}

		return _path.SetTo(Label());
	}

	void UpdateBlocked()
	{
		BlockedPath path;
		if (GetPath(path))
			_SetMarked(sPathBlocklist->Contains(path.Path()), false);
	}

	virtual void SetMarked(bool marked)
	{
		_SetMarked(marked, true);
	}

	static bool Less(const MenuItem* a, const MenuItem* b)
	{
		const BlocklistMenuItem* item1
			= static_cast<const BlocklistMenuItem*>(a);
		const BlocklistMenuItem* item2
			= static_cast<const BlocklistMenuItem*>(b);

		// directories come first
		if (item1->IsDirectoryItem() != item2->IsDirectoryItem())
			return item1->IsDirectoryItem();

		// compare the labels
		return strcasecmp(item1->Label(), item2->Label()) < 0;
	}

private:
	void _SetMarked(bool marked, bool updateBlocklist)
	{
		if (marked == IsMarked())
			return;

		// For directories toggle the availability of the submenu.
		if (IsDirectoryItem())
			SetSubmenu(marked ? NULL : fSubMenu);

		if (updateBlocklist) {
			BlockedPath path;
			if (GetPath(path)) {
				if (marked)
					sPathBlocklist->Add(path.Path());
				else
					sPathBlocklist->Remove(path.Path());
			}
		}

		MenuItem::SetMarked(marked);
	}

private:
	Node*	fNode;
	Menu*	fSubMenu;
};


class BlocklistMenu : public Menu {
public:
	BlocklistMenu()
		:
		Menu(STANDARD_MENU, kDefaultMenuTitle),
		fDirectory(NULL)
	{
	}

	~BlocklistMenu()
	{
		SetDirectory(NULL);
	}

	virtual void Entered()
	{
		_DeleteItems();

		if (fDirectory != NULL) {
			void* cookie;
			if (fDirectory->Open(&cookie, O_RDONLY) == B_OK) {
				Node* node;
				while (fDirectory->GetNextNode(cookie, &node) == B_OK) {
					BlocklistMenuItem* item = _CreateItem(node);
					node->Release();
					if (item == NULL)
						break;

					AddItem(item);

					item->UpdateBlocked();
				}
				fDirectory->Close(cookie);
			}

			SortItems(&BlocklistMenuItem::Less);
		}

		if (CountItems() > 0)
			AddSeparatorItem();
		AddItem(new(nothrow) MenuItem("Return to parent directory"));
	}

	virtual void Exited()
	{
		_DeleteItems();
	}

protected:
	void SetDirectory(Directory* directory)
	{
		if (fDirectory != NULL)
			fDirectory->Release();

		fDirectory = directory;

		if (fDirectory != NULL)
			fDirectory->Acquire();
	}

private:
	static BlocklistMenuItem* _CreateItem(Node* node)
	{
		// Get the node name and duplicate it, so we can use it as a label.
		char name[B_FILE_NAME_LENGTH];
		if (node->GetName(name, sizeof(name)) != B_OK)
			return NULL;

		// append '/' to directory labels
		bool isDirectory = node->Type() == S_IFDIR;
		if (isDirectory)
			strlcat(name, "/", sizeof(name));

		// If this is a directory, create the submenu.
		BlocklistMenu* subMenu = NULL;
		if (isDirectory) {
			subMenu = new(std::nothrow) BlocklistMenu;
			if (subMenu != NULL)
				subMenu->SetDirectory(static_cast<Directory*>(node));

		}
		ObjectDeleter<BlocklistMenu> subMenuDeleter(subMenu);

		// create the menu item
		BlocklistMenuItem* item = new(std::nothrow) BlocklistMenuItem(name,
			node, subMenu);
		if (item == NULL)
			return NULL;

		subMenuDeleter.Detach();
		return item;
	}

	void _DeleteItems()
	{
		int32 count = CountItems();
		for (int32 i = 0; i < count; i++)
			delete RemoveItemAt(0);
	}

private:
	Directory*	fDirectory;

protected:
	static const char* const kDefaultMenuTitle;
};


const char* const BlocklistMenu::kDefaultMenuTitle
	= "Mark the components to disable";


class BlocklistRootMenu : public BlocklistMenu {
public:
	BlocklistRootMenu()
		:
		BlocklistMenu()
	{
	}

	virtual void Entered()
	{
		// Get the system directory, but only if this is a packaged Haiku.
		// Otherwise blocklisting isn't supported.
		if (sBootVolume != NULL && sBootVolume->IsValid()
			&& sBootVolume->IsPackaged()) {
			SetDirectory(sBootVolume->SystemDirectory());
			SetTitle(kDefaultMenuTitle);
		} else {
			SetDirectory(NULL);
			SetTitle(sBootVolume != NULL && sBootVolume->IsValid()
				? "The selected boot volume doesn't support disabling "
				  "components!"
				: "No boot volume selected!");
		}

		BlocklistMenu::Entered();

		// rename last item
		if (MenuItem* item = ItemAt(CountItems() - 1))
			item->SetLabel("Return to safe mode menu");
	}

	virtual void Exited()
	{
		BlocklistMenu::Exited();
		SetDirectory(NULL);
	}
};


// #pragma mark - boot volume menu


class BootVolumeMenuItem : public MenuItem {
public:
	BootVolumeMenuItem(const char* volumeName)
		:
		MenuItem(volumeName),
		fStateChoiceText(NULL)
	{
	}

	~BootVolumeMenuItem()
	{
		UpdateStateName(NULL);
	}

	void UpdateStateName(PackageVolumeState* volumeState)
	{
		free(fStateChoiceText);
		fStateChoiceText = NULL;

		if (volumeState != NULL && volumeState->Name() != NULL) {
			char nameBuffer[128];
			snprintf(nameBuffer, sizeof(nameBuffer), "%s (%s)", Label(),
				volumeState->DisplayName());
			fStateChoiceText = strdup(nameBuffer);
		}

		Supermenu()->SetChoiceText(
			fStateChoiceText != NULL ? fStateChoiceText : Label());
	}

private:
	char*	fStateChoiceText;
};


class PackageVolumeStateMenuItem : public MenuItem {
public:
	PackageVolumeStateMenuItem(const char* label, PackageVolumeInfo* volumeInfo,
		PackageVolumeState*	volumeState)
		:
		MenuItem(label),
		fVolumeInfo(volumeInfo),
		fVolumeState(volumeState)
	{
		fVolumeInfo->AcquireReference();
	}

	~PackageVolumeStateMenuItem()
	{
		fVolumeInfo->ReleaseReference();
	}

	PackageVolumeInfo* VolumeInfo() const
	{
		return fVolumeInfo;
	}

	PackageVolumeState* VolumeState() const
	{
		return fVolumeState;
	}

private:
	PackageVolumeInfo*	fVolumeInfo;
	PackageVolumeState*	fVolumeState;
};


// #pragma mark -


class StringBuffer {
public:
	StringBuffer()
		:
		fBuffer(NULL),
		fLength(0),
		fCapacity(0)
	{
	}

	~StringBuffer()
	{
		free(fBuffer);
	}

	const char* String() const
	{
		return fBuffer != NULL ? fBuffer : "";
	}

	size_t Length() const
	{
		return fLength;
	}

	bool Append(const char* toAppend)
	{
		return Append(toAppend, strlen(toAppend));
	}

	bool Append(const char* toAppend, size_t length)
	{
		size_t oldLength = fLength;
		if (!_Resize(fLength + length))
			return false;

		memcpy(fBuffer + oldLength, toAppend, length);
		return true;
	}

	bool AppendQuoted(const char* toAppend)
	{
		if (!Append("\"", 1))
			return false;

		while (*toAppend) {
			if ((*toAppend == '\\' || *toAppend == '"') && !Append("\\", 1))
				return false;
			if (!Append(toAppend, 1))
				return false;
			toAppend++;
		}

		if (!Append("\"", 1))
			return false;

		return true;
	}

private:
	bool _Resize(size_t newLength)
	{
		if (newLength >= fCapacity) {
			size_t newCapacity = std::max(fCapacity, size_t(32));
			while (newLength >= newCapacity)
				newCapacity *= 2;

			char* buffer = (char*)realloc(fBuffer, newCapacity);
			if (buffer == NULL)
				return false;

			fBuffer = buffer;
			fCapacity = newCapacity;
		}

		fBuffer[newLength] = '\0';
		fLength = newLength;
		return true;
	}

private:
	char*	fBuffer;
	size_t	fLength;
	size_t	fCapacity;
};


// #pragma mark -


static StringBuffer sSafeModeOptionsBuffer;


static MenuItem*
get_continue_booting_menu_item()
{
	// It's the last item in the main menu.
	if (sMainMenu == NULL || sMainMenu->CountItems() == 0)
		return NULL;
	return sMainMenu->ItemAt(sMainMenu->CountItems() - 1);
}


static void
update_continue_booting_menu_item(status_t status)
{
	MenuItem* bootItem = get_continue_booting_menu_item();
	if (bootItem == NULL) {
		// huh?
		return;
	}

	if (status == B_OK) {
		bootItem->SetLabel("Continue booting");
		bootItem->SetEnabled(true);
		bootItem->Select(true);
	} else {
		char label[128];
		snprintf(label, sizeof(label), "Cannot continue booting (%s)",
			strerror(status));
		bootItem->SetLabel(label);
		bootItem->SetEnabled(false);
	}
}


static bool
user_menu_boot_volume(Menu* menu, MenuItem* item)
{
	if (sBootVolume->IsValid() && sBootVolume->RootDirectory() == item->Data())
		return true;

	sPathBlocklist->MakeEmpty();

	status_t status = sBootVolume->SetTo((Directory*)item->Data());
	update_continue_booting_menu_item(status);

	gBootParams.SetBool(BOOT_VOLUME_USER_SELECTED, true);
	return true;
}


static bool
user_menu_boot_volume_state(Menu* menu, MenuItem* _item)
{
	PackageVolumeStateMenuItem* item = static_cast<PackageVolumeStateMenuItem*>(
		_item);
	if (sBootVolume->IsValid() && sBootVolume->GetPackageVolumeState() != NULL
			&& sBootVolume->GetPackageVolumeState() == item->VolumeState()) {
		return true;
	}

	// Logged so that a choice can be followed on a serial console (Renga:
	// the Installer's upgrade test boots the old state this way).
	dprintf("boot menu: package state \"%s\" chosen\n", item->Label());

	BootVolumeMenuItem* volumeItem = static_cast<BootVolumeMenuItem*>(
		item->Supermenu()->Superitem());
	volumeItem->SetMarked(true);
	volumeItem->Select(true);
	volumeItem->UpdateStateName(item->VolumeState());

	sPathBlocklist->MakeEmpty();

	status_t status = sBootVolume->SetTo((Directory*)item->Data(),
		item->VolumeInfo(), item->VolumeState());
	update_continue_booting_menu_item(status);

	gBootParams.SetBool(BOOT_VOLUME_USER_SELECTED, true);
	return true;
}


static bool
debug_menu_display_current_log(Menu* menu, MenuItem* item)
{
	// get the buffer
	size_t bufferSize;
	const char* buffer = platform_debug_get_log_buffer(&bufferSize);
	if (buffer == NULL || bufferSize == 0)
		return true;

	struct TextSource : PagerTextSource {
		TextSource(const char* buffer, size_t size)
			:
			fBuffer(buffer),
			fSize(strnlen(buffer, size))
		{
		}

		virtual size_t BytesAvailable() const
		{
			return fSize;
		}

		virtual size_t Read(size_t offset, void* buffer, size_t size) const
		{
			if (offset >= fSize)
				return 0;

			if (size > fSize - offset)
				size = fSize - offset;

			memcpy(buffer, fBuffer + offset, size);
			return size;
		}

	private:
		const char*	fBuffer;
		size_t		fSize;
	};

	pager(TextSource(buffer, bufferSize));

	return true;
}


static bool
debug_menu_display_previous_syslog(Menu* menu, MenuItem* item)
{
	ring_buffer* buffer = (ring_buffer*)gKernelArgs.debug_output.Pointer();
	if (buffer == NULL)
		return true;

	struct TextSource : PagerTextSource {
		TextSource(ring_buffer* buffer)
			:
			fBuffer(buffer)
		{
		}

		virtual size_t BytesAvailable() const
		{
			return ring_buffer_readable(fBuffer);
		}

		virtual size_t Read(size_t offset, void* buffer, size_t size) const
		{
			return ring_buffer_peek(fBuffer, offset, buffer, size);
		}

	private:
		ring_buffer*	fBuffer;
	};

	pager(TextSource(buffer));

	return true;
}


static status_t
save_previous_syslog_to_volume(Directory* directory)
{
	// find an unused name
	char name[16];
	bool found = false;
	for (int i = 0; i < 99; i++) {
		snprintf(name, sizeof(name), "SYSLOG%02d.TXT", i);
		Node* node = directory->Lookup(name, false);
		if (node == NULL) {
			found = true;
			break;
		}

		node->Release();
	}

	if (!found) {
		printf("Failed to find an unused name for the syslog file!\n");
		return B_ERROR;
	}

	printf("Writing syslog to file \"%s\" ...\n", name);

	int fd = open_from(directory, name, O_RDWR | O_CREAT | O_EXCL, 0644);
	if (fd < 0) {
		printf("Failed to create syslog file!\n");
		return fd;
	}

	ring_buffer* syslogBuffer
		= (ring_buffer*)gKernelArgs.debug_output.Pointer();
	iovec vecs[2];
	int32 vecCount = ring_buffer_get_vecs(syslogBuffer, vecs);
	if (vecCount > 0) {
		size_t toWrite = ring_buffer_readable(syslogBuffer);

		ssize_t written = writev(fd, vecs, vecCount);
		if (written < 0 || (size_t)written != toWrite) {
			printf("Failed to write to the syslog file \"%s\"!\n", name);
			close(fd);
			return errno;
		}
	}

	close(fd);

	printf("Successfully wrote syslog file.\n");

	return B_OK;
}


static bool
debug_menu_add_advanced_option(Menu* menu, MenuItem* item)
{
	char buffer[256];

	size_t size = platform_get_user_input_text(menu, item, buffer,
		sizeof(buffer) - 1);

	if (size > 0) {
		buffer[size] = '\n';
		if (!sSafeModeOptionsBuffer.Append(buffer)) {
			dprintf("debug_menu_add_advanced_option(): failed to append option "
				"to buffer\n");
		}
	}

	return true;
}


static bool
debug_menu_toggle_debug_syslog(Menu* menu, MenuItem* item)
{
	gKernelArgs.keep_debug_output_buffer = item->IsMarked();
	return true;
}


static bool
debug_menu_toggle_previous_debug_syslog(Menu* menu, MenuItem* item)
{
	gKernelArgs.previous_debug_size = item->IsMarked();
	return true;
}


static bool
debug_menu_save_previous_syslog(Menu* menu, MenuItem* item)
{
	Directory* volume = (Directory*)item->Data();

	console_clear_screen();

	save_previous_syslog_to_volume(volume);

	printf("\nPress any key to continue\n");
	console_wait_for_key();

	return true;
}


static void
add_boot_volume_item(Menu* menu, Directory* volume, const char* name)
{
	BReference<PackageVolumeInfo> volumeInfo;
	PackageVolumeState* selectedState = NULL;
	if (volume == sBootVolume->RootDirectory()) {
		volumeInfo.SetTo(sBootVolume->GetPackageVolumeInfo());
		selectedState = sBootVolume->GetPackageVolumeState();
	} else {
		volumeInfo.SetTo(new(std::nothrow) PackageVolumeInfo);
		if (volumeInfo->SetTo(volume, "system/packages") == B_OK)
			selectedState = volumeInfo->States().Head();
		else
			volumeInfo.Unset();
	}

	// Display the size of this boot partition, if we can.
	Partition* partition;
	if (gRoot->GetPartitionFor(volume, &partition) == B_OK) {
		float size = partition->Size() / (1024.0 * 1024.0);
		const char* unit = "MiB";
		if (size > 1024.0) {
			size /= 1024.0;
			unit = "GiB";
		}

		char* newName = (char*)alloca(128);
		snprintf(newName, 128, "%s (%f %s)", name, size, unit);
		name = newName;
	}

	BootVolumeMenuItem* item = new(nothrow) BootVolumeMenuItem(name);
	menu->AddItem(item);

	Menu* subMenu = NULL;

	if (volumeInfo != NULL && volumeInfo->LoadOldStates() == B_OK) {
		subMenu = new(std::nothrow) Menu(CHOICE_MENU, "Select package activation state");

		for (PackageVolumeStateList::ConstIterator it
				= volumeInfo->States().GetIterator();
			PackageVolumeState* state = it.Next();) {
			PackageVolumeStateMenuItem* stateItem
				= new(nothrow) PackageVolumeStateMenuItem(state->DisplayName(),
					volumeInfo, state);
			dprintf("boot menu: volume \"%s\": package state \"%s\"\n",
				name, state->DisplayName());
			subMenu->AddItem(stateItem);
			stateItem->SetTarget(user_menu_boot_volume_state);
			stateItem->SetData(volume);

			if (state == selectedState) {
				stateItem->SetMarked(true);
				stateItem->Select(true);
				if (volume == sBootVolume->RootDirectory()) {
					item->UpdateStateName(stateItem->VolumeState());
				}
			}
		}
	}

	if (subMenu != NULL && subMenu->CountItems() > 1) {
		item->SetHelpText(
			"Enter to choose a different state to boot");
		item->SetSubmenu(subMenu);
	} else {
		delete subMenu;
		item->SetTarget(user_menu_boot_volume);
		item->SetData(volume);
	}

	if (volume == sBootVolume->RootDirectory()) {
		item->SetMarked(true);
		item->Select(true);
	}
}


/*!	Renga (F-59): the name of the system \a volume holds, into \a name:
	the distribution's name from the system package (data/distro/name,
	Renga builds since F-59), "Renga" for the Renga packages before that
	(they have the Screen recording preferences, like the Installer tells
	them apart), "Haiku" for any other packaged system. False if it holds
	none. The boot volume's packagefs is mounted already; another volume's
	system package is mounted for the look and unmounted again.
*/
static bool
volume_system_name(Directory* volume, char* name, size_t size)
{
	BootVolume temporary;
	Directory* system = NULL;
	if (volume == sBootVolume->RootDirectory()) {
		if (!sBootVolume->IsPackaged())
			return false;
		system = sBootVolume->SystemDirectory();
	} else {
		if (temporary.SetTo(volume) != B_OK || !temporary.IsPackaged())
			return false;
		system = temporary.SystemDirectory();
	}
	if (system == NULL)
		return false;

	int fd = open_from(system, "data/distro/name", O_RDONLY);
	if (fd >= 0) {
		ssize_t bytes = read(fd, name, size - 1);
		close(fd);
		if (bytes > 0) {
			name[bytes] = '\0';
			// the first line only (the loader's libc has no strpbrk())
			for (char* end = name; *end != '\0'; end++) {
				if (*end == '\r' || *end == '\n') {
					*end = '\0';
					break;
				}
			}
			if (name[0] != '\0')
				return true;
		}
	}
	fd = open_from(system, "preferences/ScreenRecording", O_RDONLY);
	if (fd >= 0) {
		close(fd);
		strlcpy(name, "Renga", size);
		return true;
	}
	strlcpy(name, "Haiku", size);
	return true;
}


/*!	Renga (F-59): whether the volume menu shows the system each volume holds
	("boot_menu_volume_system" in the kernel settings file, see
	boot_menu_timeout(); on unless it says "false"). The Boot menu
	preferences write it.
*/
static bool
boot_menu_volume_system()
{
	if (!sBootVolume->IsValid())
		return true;
	int fd = open_from(sBootVolume->RootDirectory(),
		"home/config/settings/kernel/drivers/kernel", O_RDONLY);
	if (fd < 0)
		return true;
	void* settings = load_driver_settings_file(fd);
	close(fd);
	if (settings == NULL)
		return true;
	bool show = get_driver_boolean_parameter(settings,
		"boot_menu_volume_system", true, true);
	unload_driver_settings(settings);
	return show;
}


static Menu*
add_boot_volume_menu()
{
	Menu* menu = new(std::nothrow) Menu(CHOICE_MENU, "Select Boot Volume/State");
	MenuItem* item;
	void* cookie;
	int32 count = 0;

	bool showSystem = boot_menu_volume_system();
	if (gRoot->Open(&cookie, O_RDONLY) == B_OK) {
		Directory* volume;
		while (gRoot->GetNextNode(cookie, (Node**)&volume) == B_OK) {
			// only list bootable volumes
			if (volume != sBootVolume->RootDirectory() && !is_bootable(volume))
				continue;

			char name[B_FILE_NAME_LENGTH];
			if (volume->GetName(name, sizeof(name)) == B_OK) {
				// Renga (F-59): "Haiku - Renga", what is on it, for a
				// volume whose name does not say (an upgraded volume
				// keeps its name). The text console has no dashes but
				// "-".
				char system[64];
				if (showSystem && volume_system_name(volume, system,
						sizeof(system))
					&& strcasecmp(name, system) != 0) {
					size_t length = strlen(name);
					snprintf(name + length, sizeof(name) - length, " - %s",
						system);
				}
				dprintf("boot menu: volume \"%s\"\n", name);
				add_boot_volume_item(menu, volume, name);

				count++;
			}
		}
		gRoot->Close(cookie);
	}

	if (count == 0) {
		// no boot volume found yet
		menu->AddItem(item = new(nothrow) MenuItem("<No boot volume found>"));
		item->SetType(MENU_ITEM_NO_CHOICE);
		item->SetEnabled(false);
	}

	menu->AddSeparatorItem();

	menu->AddItem(item = new(nothrow) MenuItem("Rescan volumes"));
	item->SetHelpText("Please insert a " DISTRO_NAME " CD-ROM or attach a USB "
		"disk - depending on your system, you can then boot from there.");
	item->SetType(MENU_ITEM_NO_CHOICE);
	if (count == 0)
		item->Select(true);

	menu->AddItem(item = new(nothrow) MenuItem("Return to main menu"));
	item->SetType(MENU_ITEM_NO_CHOICE);

	if (gBootParams.GetBool(BOOT_VOLUME_BOOTED_FROM_IMAGE, false)) {
		int32 bootMethod = gBootParams.GetInt32(BOOT_METHOD, BOOT_METHOD_DEFAULT);
		switch (bootMethod) {
			case BOOT_METHOD_CD:
				menu->SetChoiceText("CD-ROM");
				break;
			case BOOT_METHOD_HARD_DISK:
				menu->SetChoiceText("Hard drive");
				break;
			case BOOT_METHOD_NET:
				menu->SetChoiceText("Network");
				break;
		}
	}
	return menu;
}


static Menu*
add_safe_mode_menu()
{
	Menu* safeMenu = new(nothrow) Menu(SAFE_MODE_MENU, "Safe Mode Options");
	MenuItem* item;

	safeMenu->AddItem(item = new(nothrow) MenuItem("Safe mode"));
	item->SetData(B_SAFEMODE_SAFE_MODE);
	item->SetType(MENU_ITEM_MARKABLE);
	item->SetHelpText("Puts the system into safe mode. This can be enabled "
		"independently from the other options.");

	safeMenu->AddItem(item = new(nothrow) MenuItem("Disable user add-ons"));
	item->SetData(B_SAFEMODE_DISABLE_USER_ADD_ONS);
	item->SetType(MENU_ITEM_MARKABLE);
	item->SetHelpText("Prevents all user installed add-ons from being loaded. "
		"Only the add-ons in the system directory will be used.");

	// Renga, driver choice (docs/design/driver-choice.md 5): the kernel's
	// driver_policy reads these options
	safeMenu->AddItem(item = new(nothrow) MenuItem("Default drivers"));
	item->SetData(B_SAFEMODE_DEFAULT_DRIVERS);
	item->SetType(MENU_ITEM_MARKABLE);
	item->SetShortcut('d');
	item->SetHelpText("Ignores the drivers chosen in Devices and drivers: "
		"every device gets its default driver for this start. Shortcut: d.");

	safeMenu->AddItem(item = new(nothrow) MenuItem("Native drivers only"));
	item->SetData(B_SAFEMODE_NATIVE_DRIVERS_ONLY);
	item->SetType(MENU_ITEM_MARKABLE);
	item->SetShortcut('n');
	item->SetHelpText("Runs no Linux (LinuxKPI) or ported driver for this "
		"start; devices without a native driver have none. Shortcut: n.");

	safeMenu->AddItem(item = new(nothrow) MenuItem("Disable IDE DMA"));
	item->SetData(B_SAFEMODE_DISABLE_IDE_DMA);
	item->SetType(MENU_ITEM_MARKABLE);
	item->SetHelpText("Disables IDE DMA, increasing IDE compatibility "
		"at the expense of performance.");

#if B_HAIKU_PHYSICAL_BITS > 32
	// check whether we have memory beyond 4 GB
	bool hasMemoryBeyond4GB = false;
	for (uint32 i = 0; i < gKernelArgs.num_physical_memory_ranges; i++) {
		addr_range& range = gKernelArgs.physical_memory_range[i];
		if (range.start >= (uint64)1 << 32) {
			hasMemoryBeyond4GB = true;
			break;
		}
	}

	bool needs64BitPaging = true;
		// TODO: Determine whether 64 bit paging (i.e. PAE for x86) is needed
		// for other reasons (NX support).

	// ... add the menu item, if so
	if (hasMemoryBeyond4GB || needs64BitPaging) {
		safeMenu->AddItem(
			item = new(nothrow) MenuItem("Ignore memory beyond 4 GiB"));
		item->SetData(B_SAFEMODE_4_GB_MEMORY_LIMIT);
		item->SetType(MENU_ITEM_MARKABLE);
		item->SetHelpText("Ignores all memory beyond the 4 GiB address limit, "
			"overriding the setting in the kernel settings file.");
	}
#endif

	platform_add_menus(safeMenu);

	safeMenu->AddSeparatorItem();
	sBlocklistRootMenu = new(std::nothrow) BlocklistRootMenu;
	safeMenu->AddItem(item = new(std::nothrow) MenuItem(
		"Disable system components", sBlocklistRootMenu));
	item->SetHelpText("Allows to select system files that shall be ignored. "
		"Useful e.g. to disable drivers temporarily.");

	safeMenu->AddSeparatorItem();
	safeMenu->AddItem(item = new(nothrow) MenuItem("Return to main menu"));

	return safeMenu;
}


static Menu*
add_save_debug_syslog_menu()
{
	Menu* menu = new(nothrow) Menu(STANDARD_MENU, "Save syslog to volume ...");
	MenuItem* item;

	const char* const kHelpText = "Currently only FAT32 volumes are supported. "
		"Newly plugged in removable devices are only recognized after "
		"rebooting.";

	int32 itemsAdded = 0;

	void* cookie;
	if (gRoot->Open(&cookie, O_RDONLY) == B_OK) {
		Node* node;
		while (gRoot->GetNextNode(cookie, &node) == B_OK) {
			Directory* volume = static_cast<Directory*>(node);
			Partition* partition;
			if (gRoot->GetPartitionFor(volume, &partition) != B_OK)
				continue;

			// we support only FAT32 volumes ATM
			if (partition->content_type == NULL
				|| strcmp(partition->content_type, kPartitionTypeFAT32) != 0) {
				continue;
			}

			char name[B_FILE_NAME_LENGTH];
			if (volume->GetName(name, sizeof(name)) != B_OK)
				strlcpy(name, "unnamed", sizeof(name));

			// append offset, size, and type to the name
			size_t len = strlen(name);
			char offsetBuffer[32];
			char sizeBuffer[32];
			snprintf(name + len, sizeof(name) - len,
				" (%s, offset %s, size %s)", partition->content_type,
				size_to_string(partition->offset, offsetBuffer,
					sizeof(offsetBuffer)),
				size_to_string(partition->size, sizeBuffer,
					sizeof(sizeBuffer)));

			item = new(nothrow) MenuItem(name);
			item->SetData(volume);
			item->SetTarget(&debug_menu_save_previous_syslog);
			item->SetType(MENU_ITEM_NO_CHOICE);
			item->SetHelpText(kHelpText);
			menu->AddItem(item);
			itemsAdded++;
		}

		gRoot->Close(cookie);
	}

	if (itemsAdded == 0) {
		menu->AddItem(item
			= new(nothrow) MenuItem("No supported volumes found"));
		item->SetType(MENU_ITEM_NO_CHOICE);
		item->SetHelpText(kHelpText);
		item->SetEnabled(false);
	}

	menu->AddSeparatorItem();
	menu->AddItem(item = new(nothrow) MenuItem("Return to debug menu"));
	item->SetHelpText(kHelpText);

	return menu;
}


static Menu*
add_debug_menu()
{
	Menu* menu = new(std::nothrow) Menu(STANDARD_MENU, "Debug Options");
	MenuItem* item;

	menu->AddItem(item
		= new(nothrow) MenuItem("Enable serial debug output"));
	item->SetData("serial_debug_output");
	item->SetType(MENU_ITEM_MARKABLE);
	item->SetHelpText("Turns on forwarding the syslog output to the serial "
		"interface (default: 115200, 8N1).");

	menu->AddItem(item
		= new(nothrow) MenuItem("Enable on screen debug output"));
	item->SetData("debug_screen");
	item->SetType(MENU_ITEM_MARKABLE);
	item->SetHelpText("Displays debug output on screen while the system "
		"is booting, instead of the normal boot logo.");

	menu->AddItem(item
		= new(nothrow) MenuItem("Disable on screen paging"));
	item->SetData("disable_onscreen_paging");
	item->SetType(MENU_ITEM_MARKABLE);
	item->SetHelpText("Disables paging when on screen debug output is "
		"enabled.");

	menu->AddItem(item = new(nothrow) MenuItem("Enable debug syslog"));
	item->SetType(MENU_ITEM_MARKABLE);
	item->SetMarked(gKernelArgs.keep_debug_output_buffer);
	item->SetTarget(&debug_menu_toggle_debug_syslog);
	item->SetHelpText("Enables a special in-memory syslog buffer for this "
		"session that the boot loader will be able to access after rebooting.");

	ring_buffer* syslogBuffer
		= (ring_buffer*)gKernelArgs.debug_output.Pointer();
	bool hasPreviousSyslog
		= syslogBuffer != NULL && ring_buffer_readable(syslogBuffer) > 0;
	if (hasPreviousSyslog) {
		menu->AddItem(item = new(nothrow) MenuItem(
			"Save syslog from previous session during boot"));
		item->SetType(MENU_ITEM_MARKABLE);
		item->SetMarked(gKernelArgs.previous_debug_size);
		item->SetTarget(&debug_menu_toggle_previous_debug_syslog);
		item->SetHelpText("Saves the syslog from the previous " DISTRO_NAME
			" session to /var/log/previous_syslog when booting.");
	}

	bool currentLogItemVisible = platform_debug_get_log_buffer(NULL) != NULL;
	if (currentLogItemVisible) {
		menu->AddSeparatorItem();
		menu->AddItem(item
			= new(nothrow) MenuItem("Display current boot loader log"));
		item->SetTarget(&debug_menu_display_current_log);
		item->SetType(MENU_ITEM_NO_CHOICE);
		item->SetHelpText(
			"Displays the debug info the boot loader has logged.");
	}

	if (hasPreviousSyslog) {
		if (!currentLogItemVisible)
			menu->AddSeparatorItem();

		menu->AddItem(item
			= new(nothrow) MenuItem("Display syslog from previous session"));
		item->SetTarget(&debug_menu_display_previous_syslog);
		item->SetType(MENU_ITEM_NO_CHOICE);
		item->SetHelpText(
			"Displays the syslog from the previous " DISTRO_NAME " session.");

		menu->AddItem(item = new(nothrow) MenuItem(
			"Save syslog from previous session", add_save_debug_syslog_menu()));
		item->SetHelpText("Saves the syslog from the previous " DISTRO_NAME
			" session to disk. Currently only FAT32 volumes are supported.");
	}

	menu->AddSeparatorItem();
	menu->AddItem(item = new(nothrow) MenuItem(
		"Add advanced debug option"));
	item->SetType(MENU_ITEM_NO_CHOICE);
	item->SetTarget(&debug_menu_add_advanced_option);
	item->SetHelpText(
		"Allows advanced debugging options to be entered directly.");

	menu->AddSeparatorItem();
	menu->AddItem(item = new(nothrow) MenuItem("Return to main menu"));

	return menu;
}


static void
apply_safe_mode_options(Menu* menu)
{
	MenuItemIterator iterator = menu->ItemIterator();
	while (MenuItem* item = iterator.Next()) {
		if (item->Type() == MENU_ITEM_SEPARATOR || !item->IsMarked()
			|| item->Data() == NULL) {
			continue;
		}

		dprintf("boot menu: safe mode option %s\n",
			(const char*)item->Data());
		char buffer[256];
		if (snprintf(buffer, sizeof(buffer), "%s true\n",
				(const char*)item->Data()) >= (int)sizeof(buffer)
			|| !sSafeModeOptionsBuffer.Append(buffer)) {
			dprintf("apply_safe_mode_options(): failed to append option to "
				"buffer\n");
		}
	}
}


static void
apply_safe_mode_path_blocklist()
{
	if (sPathBlocklist->IsEmpty())
		return;

	bool success = sSafeModeOptionsBuffer.Append("BlockedEntries {\n");

	for (PathBlocklist::Iterator it = sPathBlocklist->GetIterator();
		BlockedPath* path = it.Next();) {
		success &= sSafeModeOptionsBuffer.AppendQuoted(path->Path());
		success &= sSafeModeOptionsBuffer.Append("\n", 1);
	}

	success &= sSafeModeOptionsBuffer.Append("}\n");

	if (!success) {
		dprintf("apply_safe_mode_options(): failed to append path "
			"blocklist to buffer\n");
	}
}


static bool
user_menu_reboot(Menu* menu, MenuItem* item)
{
	platform_exit();
	return true;
}


/*!	Returns the boot menu timeout in seconds configured on \a volume, or 0
	if there is none. It is the "boot_menu_timeout" parameter of the kernel
	settings file, home/config/settings/kernel/drivers/kernel, which also
	holds the other options the boot loader applies (4gb_memory_limit,
	fail_safe_video_mode, ...). This runs before load_driver_settings(),
	since the boot loader has to decide on the menu first, so it reads the
	file itself. Values are capped at kMaxBootMenuTimeout; anything that is
	not a positive number means no timeout.
*/
int32
boot_menu_timeout(BootVolume& volume)
{
	static const int32 kMaxBootMenuTimeout = 600;

	if (!volume.IsValid())
		return 0;

	int fd = open_from(volume.RootDirectory(),
		"home/config/settings/kernel/drivers/kernel", O_RDONLY);
	if (fd < 0)
		return 0;

	void* settings = load_driver_settings_file(fd);
	close(fd);
	if (settings == NULL)
		return 0;

	const char* value = get_driver_parameter(settings, "boot_menu_timeout",
		NULL, NULL);
	int32 timeout = value != NULL ? strtol(value, NULL, 10) : 0;
	unload_driver_settings(settings);

	if (timeout <= 0)
		return 0;
	return std::min(timeout, kMaxBootMenuTimeout);
}


/*!	Copies the "boot_menu_default" setting of \a volume's kernel settings
	file (see boot_menu_timeout()) to \a name: the name of the operating
	system the menu's countdown starts (an entry of the other systems the
	menu lists, see other_systems.cpp). Returns false if there is none, or
	if it names this system ("renga", "haiku" or empty), whose default entry
	is "Continue booting". The Boot menu preferences write it.
*/
static bool
boot_menu_default(BootVolume& volume, char* name, size_t size)
{
	if (!volume.IsValid())
		return false;

	int fd = open_from(volume.RootDirectory(),
		"home/config/settings/kernel/drivers/kernel", O_RDONLY);
	if (fd < 0)
		return false;

	void* settings = load_driver_settings_file(fd);
	close(fd);
	if (settings == NULL)
		return false;

	const char* value = get_driver_parameter(settings, "boot_menu_default",
		NULL, NULL);
	bool found = value != NULL && value[0] != '\0'
		&& strcasecmp(value, "renga") != 0 && strcasecmp(value, "haiku") != 0;
	if (found)
		strlcpy(name, value, size);
	unload_driver_settings(settings);
	return found;
}


// #pragma mark - restore points and recovery (Renga, boot loader batch A)


static Menu* sRecoverySafeModeMenu = NULL;


/*!	A restore point was chosen: start that package state of the boot
	volume. Logged like a choice in "Select boot volume/state", which the
	harness follows.
*/
static bool
user_menu_restore_point(Menu* menu, MenuItem* _item)
{
	PackageVolumeStateMenuItem* item
		= static_cast<PackageVolumeStateMenuItem*>(_item);
	dprintf("boot menu: package state \"%s\" chosen\n", item->Label());

	sPathBlocklist->MakeEmpty();
	status_t status = loader_state_select(*sBootVolume, item->VolumeState());
	update_continue_booting_menu_item(status);

	gBootParams.SetBool(BOOT_VOLUME_USER_SELECTED, true);
	return true;
}


/*!	"System restore points": every package state of the boot volume, the
	newest first, by plain date ("Before the update of 20 November 2026,
	15:30", see package_support.cpp), the last working one marked. NULL if
	the boot volume has only its latest state.
*/
static Menu*
add_restore_points_menu(BootVolume& volume)
{
	if (!volume.IsValid() || volume.GetPackageVolumeInfo() == NULL)
		return NULL;
	PackageVolumeInfo* info = volume.GetPackageVolumeInfo();
	if (info->LoadOldStates() != B_OK)
		return NULL;

	int32 count = 0;
	for (PackageVolumeStateList::ConstIterator it = info->States().GetIterator();
			it.Next() != NULL;)
		count++;
	if (count < 2)
		return NULL;

	PackageVolumeState* lastGood = loader_state_last_good(volume);
	Menu* menu = new(std::nothrow) Menu(CHOICE_MENU,
		"Start the system as it was at a restore point");
	if (menu == NULL)
		return NULL;

	for (PackageVolumeStateList::ConstIterator it = info->States().GetIterator();
			PackageVolumeState* state = it.Next();) {
		char label[160];
		snprintf(label, sizeof(label), "%s%s", state->DisplayName(),
			state == lastGood ? " - last working" : "");
		PackageVolumeStateMenuItem* item = new(std::nothrow)
			PackageVolumeStateMenuItem(label, info, state);
		if (item == NULL)
			break;
		menu->AddItem(item);
		item->SetTarget(user_menu_restore_point);
		item->SetData(volume.RootDirectory());
		item->SetHelpText(state->Name() == NULL
			? "The system as it is now."
			: "The system as it was then. Files and settings stay as they "
				"are; packages installed since are not used.");
		dprintf("boot menu: restore point \"%s\" (%s)\n", label,
			state->Name() != NULL ? state->Name() : "latest");
		if (state == volume.GetPackageVolumeState()) {
			item->SetMarked(true);
			item->Select(true);
		}
	}
	return menu;
}


//!	Recovery: start the last working package state.
static bool
user_menu_recovery_last_good(Menu* menu, MenuItem* item)
{
	PackageVolumeState* state = loader_state_last_good(*sBootVolume);
	dprintf("boot menu: recovery: starting the last working state \"%s\"\n",
		state != NULL ? state->DisplayName() : "latest");
	if (state != NULL) {
		sPathBlocklist->MakeEmpty();
		status_t status = loader_state_select(*sBootVolume, state);
		update_continue_booting_menu_item(status);
		gBootParams.SetBool(BOOT_VOLUME_USER_SELECTED, true);
	}
	return true;
}


//!	Recovery when the latest state was the last working one: safe mode.
static bool
user_menu_recovery_safe_mode(Menu* menu, MenuItem* item)
{
	dprintf("boot menu: recovery: starting in safe mode\n");
	if (sRecoverySafeModeMenu != NULL) {
		for (int32 i = 0; MenuItem* option = sRecoverySafeModeMenu->ItemAt(i);
				i++) {
			if (option->Data() != NULL
				&& strcmp((const char*)option->Data(), B_SAFEMODE_SAFE_MODE)
					== 0) {
				option->SetMarked(true);
				break;
			}
		}
	}
	return true;
}


/*!	The recovery entries at the top of the main menu, after two starts that
	never reached the desktop: a line saying so, then "Start the last
	working system (<date>)" if that is an older state than the latest,
	which is returned as the entry the countdown starts. If the latest
	state was the last working one (the failures did not come with an
	update), "Start in safe mode" is offered instead and NULL returned:
	the countdown then continues booting normally, since an automatic
	start in safe mode would surprise more than it helps.
*/
static MenuItem*
add_recovery_items(Menu* menu, BootVolume& volume, Menu* safeModeMenu)
{
	sRecoverySafeModeMenu = safeModeMenu;

	char text[160];
	snprintf(text, sizeof(text), "The last %" B_PRIu32 " starts did not reach "
		"the desktop.", loader_state_failed_starts());
	MenuItem* item = new(std::nothrow) MenuItem(text);
	if (item == NULL)
		return NULL;
	item->SetEnabled(false);
		// a line of text, skipped by the cursor
	menu->AddItem(item);

	// Renga, driver choice (docs/design/driver-choice.md 4.5): after two
	// unconfirmed starts the kernel runs the default drivers instead of
	// the ones chosen in Devices and drivers, if there are any
	int policy = open_from(volume.RootDirectory(),
		"home/config/settings/kernel/drivers/driver_policy", O_RDONLY);
	if (policy >= 0) {
		close(policy);
		item = new(std::nothrow) MenuItem("The drivers chosen in Devices and "
			"drivers are not used for this start.");
		if (item != NULL) {
			item->SetEnabled(false);
			menu->AddItem(item);
			dprintf("boot menu: recovery: chosen drivers not used\n");
		}
	}

	PackageVolumeState* lastGood = loader_state_last_good(volume);
	if (lastGood != NULL) {
		snprintf(text, sizeof(text), "Start the last working system (%s)",
			lastGood->DisplayName());
		item = new(std::nothrow) MenuItem(text);
		if (item == NULL)
			return NULL;
		item->SetTarget(user_menu_recovery_last_good);
		item->SetHelpText("Starts the system state that last reached the "
			"desktop. Your files and settings stay as they are.");
	} else {
		item = new(std::nothrow) MenuItem("Start in safe mode");
		if (item == NULL)
			return NULL;
		item->SetTarget(user_menu_recovery_safe_mode);
		item->SetHelpText("Starts without the drivers and add-ons that are "
			"not needed to reach the desktop.");
	}
	item->SetShortcut('l');
	menu->AddItem(item);
	menu->AddSeparatorItem();

	dprintf("boot menu: recovery: %" B_PRIu32 " failed starts, offering "
		"\"%s\"\n", loader_state_failed_starts(), item->Label());
	return lastGood != NULL ? item : NULL;
}


/*!	Shows the boot menu. With a \a timeout (in seconds, see
	boot_menu_timeout()) the menu counts down and then continues booting
	\a _bootVolume, unless a key is pressed first; without one it waits for
	the user, as when they asked for the menu at boot.
*/
status_t
user_menu(BootVolume& _bootVolume, PathBlocklist& _pathBlocklist,
	int32 timeout)
{

	Menu* menu = new(std::nothrow) Menu(MAIN_MENU);

	sMainMenu = menu;
	sBootVolume = &_bootVolume;
	sPathBlocklist = &_pathBlocklist;

	Menu* safeModeMenu = NULL;
	Menu* debugMenu = NULL;
	MenuItem* item;

	TRACE(("user_menu: enter\n"));

	// Renga (boot loader batch A): after two starts that never reached the
	// desktop, the recovery entries come first. The safe mode menu is
	// made before them, since one of them may mark its "Safe mode".
	safeModeMenu = add_safe_mode_menu();
	MenuItem* recoveryItem = NULL;
	if (loader_state_needs_recovery() && _bootVolume.IsValid())
		recoveryItem = add_recovery_items(menu, _bootVolume, safeModeMenu);

	// Add boot volume
	menu->AddItem(item = new(std::nothrow) MenuItem("Select boot volume/state",
		add_boot_volume_menu()));

	// Renga: the boot volume's package states by date, one level down
	if (Menu* restorePoints = add_restore_points_menu(_bootVolume)) {
		menu->AddItem(item = new(std::nothrow) MenuItem(
			"System restore points", restorePoints));
		item->SetHelpText("A restore point is saved before every update. "
			"Enter to start the system as it was at one of them.");
	}

	// Add safe mode
	menu->AddItem(item = new(std::nothrow) MenuItem("Select safe mode options",
		safeModeMenu));
	item->SetShortcut('s');

	// add debug menu
	menu->AddItem(item = new(std::nothrow) MenuItem("Select debug options",
		debugMenu = add_debug_menu()));

	// Add platform dependent menus
	platform_add_menus(menu);

	menu->AddSeparatorItem();
	MenuItem* separator = menu->ItemAt(menu->CountItems() - 1);

	// Other operating systems (Renga, F-22), between the loader's own
	// entries and "Reboot"; the countdown may start one of them.
	char defaultName[BootOtherSystems::kMaxNameLength];
	// "Restart into..." another system comes before the configured default
	bool hasDefault = loader_state_next_system(defaultName,
			sizeof(defaultName))
		|| boot_menu_default(_bootVolume, defaultName, sizeof(defaultName));
	MenuItem* otherDefault = NULL;
	other_systems_add_to_menu(menu, separator,
		hasDefault ? defaultName : NULL, &otherDefault);

	menu->AddItem(item = new(std::nothrow) MenuItem("Reboot"));
	item->SetTarget(user_menu_reboot);
	item->SetShortcut('r');

	menu->AddItem(item = new(std::nothrow) MenuItem("Continue booting"));
	if (!_bootVolume.IsValid()) {
		item->SetLabel("Cannot continue booting (Boot volume is not valid)");
		item->SetEnabled(false);
		menu->ItemAt(0)->Select(true);
	} else {
		item->SetShortcut('b');

		if (recoveryItem != NULL) {
			// the recovery entry is the default, with or without a timeout
			recoveryItem->Select(true);
			if (timeout > 0)
				menu->SetTimeout(timeout * 1000000LL, recoveryItem);
		} else if (timeout > 0) {
			// Start on the default entry, so that the countdown shows what
			// it will do and Return does the same right away.
			MenuItem* defaultItem = otherDefault != NULL ? otherDefault : item;
			defaultItem->Select(true);
			menu->SetTimeout(timeout * 1000000LL, defaultItem);
		}
	}

	menu->Run();

	apply_safe_mode_options(safeModeMenu);
	apply_safe_mode_options(debugMenu);
	apply_safe_mode_path_blocklist();
	add_safe_mode_settings(sSafeModeOptionsBuffer.String());
	other_systems_cleanup();
	sRecoverySafeModeMenu = NULL;
	delete menu;


	TRACE(("user_menu: leave\n"));

	sMainMenu = NULL;
	sBlocklistRootMenu = NULL;
	sBootVolume = NULL;
	sPathBlocklist = NULL;
	return B_OK;
}
