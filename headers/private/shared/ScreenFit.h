/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _RENGA_SCREEN_FIT_H
#define _RENGA_SCREEN_FIT_H


/*!	Renga (batch 12, large-font audit): windows that fit the screen at any
	system font size.

	fit_to_screen() returns a window's content as it is when its minimum
	size fits the screen, and otherwise the content inside a scroll view
	(with a bar only in the direction that does not fit) whose minimum is
	what the screen allows; the content is laid out at least at its own
	minimum size, so nothing on it is squeezed or cut off.

	WrappingNote is a note or explanation that wraps to the width it gets
	instead of asking for its whole text on one line (a BStringView does,
	and long notes made windows wider than the screen at large fonts).
	WrappingCheckBox is the same for a check box's label (batch 21,
	Control Panel audit: long labels made six pages scroll sideways).
	FlowRow is a row of controls (buttons, menu fields) that goes on in a
	second line when it is narrower than all of them side by side.

	size_window_to_screen() sizes a laid-out window to its layout's
	preferred size, clamped to the screen (never below the layout's
	minimum) and moves it fully on screen.

	Header only, so that each Renga program can use it without a library
	change (UsePrivateHeaders shared).
*/


#include <CheckBox.h>
#include <ControlLook.h>
#include <Font.h>
#include <Layout.h>
#include <Screen.h>
#include <ScrollBar.h>
#include <ScrollView.h>
#include <String.h>
#include <StringView.h>
#include <TextView.h>
#include <TwoDimensionalLayout.h>
#include <View.h>
#include <Window.h>

#include <math.h>

#include <algorithm>
#include <string>
#include <vector>


namespace BPrivate {


//!	The largest window content a screen can show, beside the decorations.
static inline BSize
screen_content_limit(const BWindow* window = NULL)
{
	BRect frame(0, 0, 1023, 767);
	if (window != NULL) {
		BScreen screen(const_cast<BWindow*>(window));
		if (screen.IsValid())
			frame = screen.Frame();
	} else {
		BScreen screen;
		if (screen.IsValid())
			frame = screen.Frame();
	}
	// the window border on both sides and the tab plus the border on the
	// bottom, from the plain font as the decorator sizes its tab
	float tab = ceilf(be_plain_font->Size() * 1.6f) + 10;
	return BSize(frame.Width() - 20, frame.Height() - tab - 20);
}


/*!	Grows \a content (laid out at \a width x \a height) to the bottom of
	its lowest child, laying it out again, when a child reaches below it:
	a minimum size cached before the child grew (a tab view whose shown
	tab is taller) left the child cut off at the bottom. Returns the
	height. For the scrollers that lay a page out themselves (batch 21).
*/
static inline float
fit_children(BView* content, float width, float height)
{
	float bottom = 0;
	for (int32 i = 0; BView* child = content->ChildAt(i); i++) {
		if (!child->IsHidden(content))
			bottom = std::max(bottom, child->Frame().bottom);
	}
	if (BTwoDimensionalLayout* layout = dynamic_cast<BTwoDimensionalLayout*>(
			content->GetLayout())) {
		float left, top, right, insetBottom;
		layout->GetInsets(&left, &top, &right, &insetBottom);
		bottom += insetBottom;
	}
	bottom = ceilf(bottom);
	if (bottom > height + 0.5f) {
		height = bottom;
		content->ResizeTo(width, height);
		content->Layout(true);
	}
	return height;
}


class ScreenFitScroller : public BView {
public:
	ScreenFitScroller(BView* content, BSize limit)
		:
		BView(content->Name(), B_WILL_DRAW | B_FRAME_EVENTS),
		fContent(content),
		fLimit(limit)
	{
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		AddChild(content);
	}

	virtual void AttachedToWindow()
	{
		BView::AttachedToWindow();
		_Layout();
	}

	virtual void FrameResized(float width, float height)
	{
		BView::FrameResized(width, height);
		_Layout();
	}

	virtual BSize MinSize()
	{
		BSize min = fContent->MinSize();
		return BSize(std::min(min.width, fLimit.width),
			std::min(min.height, fLimit.height));
	}

	virtual BSize PreferredSize()
	{
		BSize preferred = fContent->PreferredSize();
		return BSize(std::min(preferred.width, fLimit.width),
			std::min(preferred.height, fLimit.height));
	}

	virtual BSize MaxSize()
	{
		return BSize(B_SIZE_UNLIMITED, B_SIZE_UNLIMITED);
	}

	virtual void InvalidateLayout(bool descendants = false)
	{
		BView::InvalidateLayout(descendants);
		if (Window() != NULL)
			_Layout();
	}

protected:
	virtual void DoLayout()
	{
		// a window laid out again lays the content out again at its
		// current minimum (batch 21)
		_Layout();
	}

public:

private:
	void _Layout()
	{
		BSize min = fContent->MinSize();
		BSize max = fContent->MaxSize();
		float width = std::max(Bounds().Width(), min.width);
		float height = std::max(Bounds().Height(), min.height);
		width = std::min(width, std::max(max.width, min.width));
		height = std::min(height, std::max(max.height, min.height));
		fContent->MoveTo(0, 0);
		fContent->ResizeTo(width, height);
		// and its views at that size now: ResizeTo() leaves a content
		// whose layout is already invalid to a later window layout, which
		// did not always come, and a shrunk page kept taller views inside
		// it (batch 21, largefont audit)
		fContent->Layout(true);
		height = fit_children(fContent, width, height);
		float step = ceilf(be_plain_font->Size() * 1.6f);
		if (BScrollBar* bar = ScrollBar(B_VERTICAL)) {
			float range = std::max(0.0f, height - Bounds().Height());
			bar->SetRange(0, range);
			bar->SetProportion(range > 0 ? Bounds().Height() / height : 1.0f);
			bar->SetSteps(step, Bounds().Height());
		}
		if (BScrollBar* bar = ScrollBar(B_HORIZONTAL)) {
			float range = std::max(0.0f, width - Bounds().Width());
			bar->SetRange(0, range);
			bar->SetProportion(range > 0 ? Bounds().Width() / width : 1.0f);
			bar->SetSteps(step, Bounds().Width());
		}
	}

	BView*	fContent;
	BSize	fLimit;
};


/*!	Invalidates the layout of \a view and of every view above it, and of
	their layouts. A view whose height follows its width (the wrapping
	views below) calls it after the layout pass, when its height changed:
	BView::InvalidateLayout() stops at a view whose layout is already
	invalid (or being done), so a change inside a page that was hidden
	in a card layout never reached the scroll view around the pages, and
	the taller page was cut off (batch 21, found by the largefont audit
	of the Audio preference).
*/
static inline void
invalidate_ancestors(BView* view)
{
	for (BView* current = view; current != NULL;
			current = current->Parent()) {
		if (BLayout* layout = current->GetLayout())
			layout->InvalidateLayout();
		current->InvalidateLayout();
	}
	// and lay the window out at once, all of it, twice: a view whose
	// layout counts as valid is skipped with everything inside it, so a
	// page that grew was not laid out again; and the wrapping views learn
	// their width in the first pass and give their height in the second
	// (so that the layout is right as soon as it is done, as the
	// largefont audit measures it). Heights follow widths only, so the
	// answers settle; nested calls wait for this one.
	static bool sLayingOut = false;
	BWindow* window = view->Window();
	if (window != NULL && !sLayingOut) {
		sLayingOut = true;
		window->Layout(true);
		// what the first pass measured, asked for again: every view's
		// layout invalid (after a layout pass none is still invalid, so
		// this reaches all of them), then laid out
		for (int32 i = 0; BView* child = window->ChildAt(i); i++)
			child->InvalidateLayout(true);
		window->Layout(true);
		sLayingOut = false;
	}
}


/*!	A note that wraps: a read-only BTextView whose height follows its
	line count at the width the layout gives it (the same approach as the
	Welcome's paragraphs: no height-for-width, which sent layouts round in
	a loop; the height only changes when the width or the text does).
	\a tint lightens the text as notes do (B_LIGHTEN_1_TINT), or 0.
*/
class WrappingNote : public BTextView {
public:
	WrappingNote(const char* name, const char* text, float tint = 0)
		:
		BTextView(name, be_plain_font, NULL, B_WILL_DRAW | B_FRAME_EVENTS),
		fColor(B_PANEL_TEXT_COLOR),
		fTint(tint),
		fEnabled(true),
		fHeight(-1),
		fWidth(-1)
	{
		MakeEditable(false);
		MakeSelectable(false);
		SetWordWrap(true);
		SetStylable(false);
		SetInsets(0, 0, 0, 0);
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		SetLowUIColor(B_PANEL_BACKGROUND_COLOR);
		BTextView::SetText(text);
		_SetHeight(_Estimate());
	}

	virtual void SetText(const char* text, const text_run_array* runs = NULL)
	{
		BTextView::SetText(text, runs);
		_ApplyColor();
		if (Window() != NULL)
			_Measure();
		else
			_SetHeight(_Estimate());
	}

	void SetTint(float tint)
	{
		fTint = tint;
		_ApplyColor();
	}

	//!	Greyed, as a disabled control's label is (piece 12: a note that
	//!	labels a control follows it, as the boot menu timeout's does).
	void SetEnabled(bool enabled)
	{
		if (enabled == fEnabled)
			return;
		fEnabled = enabled;
		_ApplyColor();
		Invalidate();
	}

	bool IsEnabled() const
	{
		return fEnabled;
	}

	//!	The text's colour, a ui_color (B_FAILURE_COLOR for a warning).
	void SetTextColor(color_which which)
	{
		fColor = which;
		_ApplyColor();
		Invalidate();
	}

	virtual void AttachedToWindow()
	{
		BTextView::AttachedToWindow();
		if (Parent() != NULL) {
			SetViewUIColor(Parent()->ViewUIColor());
			SetLowUIColor(Parent()->ViewUIColor());
		}
		_ApplyColor();
		_Measure();
	}

	virtual void FrameResized(float width, float height)
	{
		BTextView::FrameResized(width, height);
		if (width != fWidth)
			_Measure();
	}

	virtual void MessageReceived(BMessage* message)
	{
		if (message->what == kMsgRelayout) {
			invalidate_ancestors(this);
			return;
		}
		if (message->what == B_COLORS_UPDATED)
			_ApplyColor();
		BTextView::MessageReceived(message);
	}

protected:
	virtual void DoLayout()
	{
		// the width is known here: wrap the text at it and take the
		// height at once (batch 21), as WrappingCheckBox does; the views
		// above are asked again after this layout
		BTextView::DoLayout();
		float width = Bounds().Width();
		if (width == fWidth || width < 10 || Window() == NULL)
			return;
		BTextView::FrameResized(width, Bounds().Height());
			// BTextView wraps the text at its new width
		fWidth = width;
		float height = ceilf(TextHeight(0, CountLines() - 1) + 2);
		if (fabsf(height - fHeight) >= 1) {
			_SetSizes(height);
			Window()->PostMessage(kMsgRelayout, this);
		}
	}

private:
	void _ApplyColor()
	{
		rgb_color color = ui_color(fColor);
		if (fTint != 0)
			color = tint_color(color, fTint);
		if (!fEnabled)
			color = disable_color(color, ViewColor());
		BFont font;
		GetFontAndColor(0, &font);
		SetFontAndColor(&font, B_FONT_ALL, &color);
	}

	float _Estimate()
	{
		// a line as wide as the preferred width, words a fifth short
		float lines = ceilf(be_plain_font->StringWidth(Text()) * 1.2f
			/ _PreferredWidth());
		for (const char* c = Text(); *c != '\0'; c++) {
			if (*c == '\n')
				lines++;
		}
		font_height metrics;
		be_plain_font->GetHeight(&metrics);
		return std::max(1.0f, lines)
			* ceilf(metrics.ascent + metrics.descent + metrics.leading) + 2;
	}

	float _PreferredWidth()
	{
		return std::min(ceilf(be_plain_font->StringWidth(Text()) + 4),
			ceilf(be_plain_font->Size() * 34));
	}

	void _Measure()
	{
		fWidth = Bounds().Width();
		if (fWidth < 10 || Window() == NULL)
			return;
		_SetHeight(TextHeight(0, CountLines() - 1) + 2);
	}

	void _SetHeight(float height)
	{
		height = ceilf(height);
		if (fabsf(height - fHeight) < 1)
			return;
		_SetSizes(height);
		if (Window() != NULL)
			invalidate_ancestors(this);
		else
			InvalidateLayout();
	}

	void _SetSizes(float height)
	{
		fHeight = height;
		float minWidth = std::min(_PreferredWidth(),
			ceilf(be_plain_font->Size() * 12));
		SetExplicitMinSize(BSize(minWidth, height));
		SetExplicitPreferredSize(BSize(_PreferredWidth(), height));
		SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, height));
	}

	static const uint32 kMsgRelayout = 'wnRl';

	color_which	fColor;
	float	fTint;
	bool	fEnabled;
	float	fHeight;
	float	fWidth;
};


/*!	A check box whose label wraps to the width it gets, instead of asking
	for the whole label on one line (BCheckBox draws its label on one line,
	cut with "..." when narrower). It is a BCheckBox: name, label, value,
	message, keyboard and clicks are BCheckBox's; only the label's drawing
	and the size differ. The box and the first line sit where BCheckBox
	puts them; each further line is one line height lower. As WrappingNote,
	the height follows the line count at the width the layout gives (no
	height-for-width).
*/
class WrappingCheckBox : public BCheckBox {
public:
	WrappingCheckBox(const char* name, const char* label, BMessage* message,
		uint32 flags = B_WILL_DRAW | B_NAVIGABLE)
		:
		BCheckBox(name, label, message, flags | B_FRAME_EVENTS),
		fLines(0),
		fWidth(-1)
	{
		_SetLines(_Wrap(_TextWidthFor(_PreferredWidth())).size());
	}

	virtual void SetLabel(const char* label)
	{
		BCheckBox::SetLabel(label);
		fWidth = -1;
		_Measure();
	}

	virtual void AttachedToWindow()
	{
		BCheckBox::AttachedToWindow();
		_Measure();
	}

	virtual void FrameResized(float width, float height)
	{
		BCheckBox::FrameResized(width, height);
		if (width != fWidth)
			_Measure();
	}

	virtual void MessageReceived(BMessage* message)
	{
		if (message->what == kMsgRelayout) {
			invalidate_ancestors(this);
			return;
		}
		BCheckBox::MessageReceived(message);
	}

protected:
	virtual void DoLayout()
	{
		// the width is known here: the height for it, at once (the
		// layout cannot be invalidated during a layout, so the views
		// above are asked again after it, and a second pass of
		// invalidate_ancestors() uses it)
		BCheckBox::DoLayout();
		float width = Bounds().Width();
		if (width == fWidth || width < 10 || Window() == NULL)
			return;
		fWidth = width;
		size_t lines = _Wrap(Bounds().right - _TextLeft()).size();
		if (lines != fLines) {
			_SetSizes(lines);
			Window()->PostMessage(kMsgRelayout, this);
		}
	}

public:

	virtual void Draw(BRect updateRect)
	{
		rgb_color base = ViewColor();
		uint32 flags = be_control_look->Flags(this);
		font_height metrics;
		GetFontHeight(&metrics);
		BRect box = _Box(metrics);
		BRect rect(box);
		be_control_look->DrawCheckBox(this, rect, updateRect, base, flags);

		float left = box.right + 1 + be_control_look->DefaultLabelSpacing();
		float single = ceilf(6.0f + metrics.ascent + metrics.descent);
		float line = _LineHeight(metrics);
		std::vector<std::string> lines
			= _Wrap(Bounds().right - left);
		const BAlignment alignment(B_ALIGN_LEFT, B_ALIGN_VERTICAL_CENTER);
		for (size_t i = 0; i < lines.size(); i++) {
			BRect lineRect(left, i * line, Bounds().right,
				i * line + single - 1);
			be_control_look->DrawLabel(this, lines[i].c_str(), NULL,
				lineRect, updateRect, base, flags, alignment);
		}
	}

private:
	static BRect _Box(const font_height& metrics)
	{
		// as BCheckBox::_CheckBoxFrame()
		return BRect(0.0f, 2.0f, ceilf(3.0f + metrics.ascent),
			ceilf(5.0f + metrics.ascent));
	}

	static float _LineHeight(const font_height& metrics)
	{
		return ceilf(metrics.ascent + metrics.descent + metrics.leading);
	}

	float _TextLeft()
	{
		font_height metrics;
		be_plain_font->GetHeight(&metrics);
		return _Box(metrics).right + 1
			+ be_control_look->DefaultLabelSpacing();
	}

	float _TextWidthFor(float width)
	{
		return width - _TextLeft();
	}

	float _PreferredWidth()
	{
		const char* label = Label() != NULL ? Label() : "";
		return _TextLeft() + std::min(ceilf(be_plain_font->StringWidth(label)
			+ 2), ceilf(be_plain_font->Size() * 34));
	}

	float _MinWidth()
	{
		// the longest word, and at most twelve ems of text
		const char* label = Label() != NULL ? Label() : "";
		float longest = 0;
		std::string word;
		for (const char* c = label; ; c++) {
			if (*c == ' ' || *c == '\0') {
				longest = std::max(longest,
					be_plain_font->StringWidth(word.c_str()));
				word.clear();
				if (*c == '\0')
					break;
			} else
				word += *c;
		}
		float text = std::min(ceilf(be_plain_font->StringWidth(label) + 2),
			ceilf(be_plain_font->Size() * 12));
		return _TextLeft() + std::max(text, ceilf(longest + 2));
	}

	//!	The label in lines no wider than \a width (a word longer than
	//	that gets a line of its own).
	std::vector<std::string> _Wrap(float width)
	{
		std::vector<std::string> lines;
		const char* label = Label() != NULL ? Label() : "";
		std::string current, word;
		for (const char* c = label; ; c++) {
			if (*c != ' ' && *c != '\0' && *c != '\n') {
				word += *c;
				continue;
			}
			if (!word.empty()) {
				std::string joined = current.empty() ? word
					: current + " " + word;
				if (!current.empty()
					&& be_plain_font->StringWidth(joined.c_str()) > width) {
					lines.push_back(current);
					current = word;
				} else
					current = joined;
				word.clear();
			}
			if (*c == '\n' || *c == '\0') {
				if (!current.empty() || *c == '\n')
					lines.push_back(current);
				current.clear();
			}
			if (*c == '\0')
				break;
		}
		if (lines.empty())
			lines.push_back("");
		return lines;
	}

	void _Measure()
	{
		fWidth = Bounds().Width();
		if (fWidth < 10 || Window() == NULL)
			return;
		font_height metrics;
		be_plain_font->GetHeight(&metrics);
		_SetLines(_Wrap(Bounds().right - (_Box(metrics).right + 1
			+ be_control_look->DefaultLabelSpacing())).size());
		Invalidate();
	}

	void _SetLines(size_t lines)
	{
		if (lines == fLines && fLines != 0)
			return;
		_SetSizes(lines);
		if (Window() != NULL)
			invalidate_ancestors(this);
		else
			InvalidateLayout();
	}

	void _SetSizes(size_t lines)
	{
		fLines = lines;
		font_height metrics;
		be_plain_font->GetHeight(&metrics);
		float height = ceilf(6.0f + metrics.ascent + metrics.descent)
			+ (lines - 1) * _LineHeight(metrics);
		SetExplicitMinSize(BSize(_MinWidth(), height));
		SetExplicitPreferredSize(BSize(_PreferredWidth(), height));
		// no wider than the label needs, as BCheckBox: a click beside a
		// short label does not toggle it
		SetExplicitMaxSize(BSize(_PreferredWidth(), height));
	}

	static const uint32 kMsgRelayout = 'wcRl';

	size_t	fLines;
	float	fWidth;
};


/*!	A row of views, left to right, that wraps to further lines when the
	width it gets is less than they need side by side (like a paragraph of
	words). Its minimum width is its widest child's; each child gets its
	preferred width, or the whole line when that is less. As WrappingNote,
	the height follows the line count at the width the layout gives (no
	height-for-width): DoLayout() places the children and, when the height
	changed, asks for a new layout once this one is over (BView ignores
	InvalidateLayout() while a layout is in progress).
*/
class FlowRow : public BView {
public:
	FlowRow(const char* name)
		:
		BView(name, B_FRAME_EVENTS),
		fHeight(-1)
	{
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	}

	FlowRow* Add(BView* view)
	{
		AddChild(view);
		fHeight = -1;
		InvalidateLayout();
		return this;
	}

	virtual void AttachedToWindow()
	{
		BView::AttachedToWindow();
		if (Parent() != NULL)
			SetViewUIColor(Parent()->ViewUIColor());
	}

	virtual BSize MinSize()
	{
		float width = 0;
		for (int32 i = 0; BView* child = ChildAt(i); i++) {
			if (!child->IsHidden(this))
				width = std::max(width, child->MinSize().width);
		}
		return BSize(width, _Height());
	}

	virtual BSize PreferredSize()
	{
		float width = 0;
		int32 count = 0;
		for (int32 i = 0; BView* child = ChildAt(i); i++) {
			if (child->IsHidden(this))
				continue;
			width += _Width(child);
			count++;
		}
		if (count > 1)
			width += (count - 1) * _Spacing();
		return BSize(width, _Height());
	}

	virtual BSize MaxSize()
	{
		return BSize(B_SIZE_UNLIMITED, _Height());
	}

	virtual BAlignment LayoutAlignment()
	{
		return BAlignment(B_ALIGN_USE_FULL_WIDTH, B_ALIGN_TOP);
	}

	virtual void LayoutInvalidated(bool descendants)
	{
		fHeight = -1;
	}

	virtual void MessageReceived(BMessage* message)
	{
		if (message->what == kMsgRelayout) {
			invalidate_ancestors(this);
			return;
		}
		BView::MessageReceived(message);
	}

protected:
	virtual void DoLayout()
	{
		float height = _Place(Bounds().Width(), true);
		if (fabsf(height - fHeight) >= 1) {
			fHeight = height;
			if (Window() != NULL)
				Window()->PostMessage(kMsgRelayout, this);
		}
	}

private:
	float _Spacing()
	{
		return be_control_look->DefaultItemSpacing();
	}

	static float _Width(BView* child)
	{
		return std::max(child->PreferredSize().width,
			child->MinSize().width);
	}

	float _Height()
	{
		if (fHeight < 0) {
			// before a layout: at the current width, or on one line
			float width = Bounds().Width();
			if (Window() == NULL || width < 10)
				width = PreferredSize_NoHeight();
			fHeight = _Place(width, false);
		}
		return fHeight;
	}

	float PreferredSize_NoHeight()
	{
		float width = 0;
		int32 count = 0;
		for (int32 i = 0; BView* child = ChildAt(i); i++) {
			if (child->IsHidden(this))
				continue;
			width += _Width(child);
			count++;
		}
		return width + std::max(0, (int)count - 1) * _Spacing();
	}

	//!	Lays the children out in lines no wider than \a width (moves them
	//	when \a move); returns the height they take.
	float _Place(float width, bool move)
	{
		float spacing = _Spacing();
		float x = 0, y = 0, lineHeight = 0;
		int32 lineStart = 0;
		int32 count = CountChildren();
		std::vector<float> widths(count), heights(count);
		for (int32 i = 0; i < count; i++) {
			BView* child = ChildAt(i);
			if (child->IsHidden(this)) {
				widths[i] = -1;
				continue;
			}
			widths[i] = std::min(_Width(child), std::max(width,
				child->MinSize().width));
			heights[i] = std::max(child->PreferredSize().height,
				child->MinSize().height);
		}
		for (int32 i = 0; i <= count; i++) {
			bool end = i == count;
			if (!end && widths[i] < 0)
				continue;
			if (end || (x > 0 && x + widths[i] > width + 0.5f)) {
				// close the line: centre its items vertically
				if (move) {
					for (int32 j = lineStart; j < i; j++) {
						if (widths[j] < 0)
							continue;
						BView* child = ChildAt(j);
						child->MoveTo(child->Frame().left,
							y + floorf((lineHeight - heights[j]) / 2));
					}
				}
				if (end)
					break;
				y += lineHeight + spacing;
				x = 0;
				lineHeight = 0;
				lineStart = i;
			}
			if (move) {
				BView* child = ChildAt(i);
				child->MoveTo(x, y);
				child->ResizeTo(widths[i], heights[i]);
				child->Layout(false);
			}
			x += widths[i] + spacing;
			lineHeight = std::max(lineHeight, heights[i]);
		}
		return ceilf(y + lineHeight);
	}

	static const uint32 kMsgRelayout = 'flRl';

	float	fHeight;
};


/*!	\a label and \a control in a FlowRow: the control goes under its label
	when they do not fit side by side (give the control no label of its
	own). The label is a BStringView named "<name>Label".
*/
static inline FlowRow*
labeled_flow(const char* name, const char* label, BView* control)
{
	BString labelName(name);
	labelName << "Label";
	return (new FlowRow(name))->Add(new BStringView(labelName.String(),
		label))->Add(control);
}


/*!	\a content as it is if its minimum size is within \a limit (see
	screen_content_limit(); subtract what the window adds around the
	content), else in a scroll view.
*/
static inline BView*
fit_to_screen(BView* content, BSize limit, bool alwaysVertical = false)
{
	// \a alwaysVertical: content that wraps (WrappingNote, FlowRow) gets
	// taller when its window is made narrow, which the minimum measured
	// here cannot know; such content always scrolls vertically (batch 21)
	BSize min = content->MinSize();
	bool horizontal = min.width > limit.width;
	bool vertical = alwaysVertical || min.height > limit.height;
	if (!horizontal && !vertical)
		return content;
	// room for the bars themselves
	if (horizontal)
		limit.height -= be_control_look->GetScrollBarWidth(B_HORIZONTAL);
	if (vertical)
		limit.width -= be_control_look->GetScrollBarWidth(B_VERTICAL);
	return new BScrollView(content->Name(),
		new ScreenFitScroller(content, limit), 0, horizontal, vertical,
		B_NO_BORDER);
}


/*!	The window at its layout's preferred size, clamped to the screen and
	never below the layout's minimum, fully on screen. Call once the
	window's layout is complete, before Show().
*/
static inline void
size_window_to_screen(BWindow* window)
{
	BLayout* layout = window->GetLayout();
	if (layout == NULL)
		return;
	BSize preferred = layout->PreferredSize();
	BSize min = layout->MinSize();
	BSize limit = screen_content_limit(window);
	float width = std::max(std::min(preferred.width, limit.width),
		min.width);
	float height = std::max(std::min(preferred.height, limit.height),
		min.height);
	window->ResizeTo(width, height);
	window->MoveOnScreen(B_MOVE_IF_PARTIALLY_OFFSCREEN);
}


}	// namespace BPrivate


#endif	// _RENGA_SCREEN_FIT_H
