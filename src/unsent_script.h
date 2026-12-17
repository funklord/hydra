#pragma once

// Text in a box somebody would have to write again: a message, a comment, a
// form. Not a search, and not a box still saying what it came with. In the
// page's frames and shadow trees; what another site's frame holds cannot be
// read, so one that has the cursor counts.
inline constexpr const char *k_unsent_script = R"((() => {
	const search = /search|query|^q$/i;
	const written = e => {
		if (e.isContentEditable)
			return !(e.parentElement && e.parentElement.isContentEditable) && e.textContent.trim() !== '';
		if (e.localName === 'input' && !/^(text|email|url|tel|number)$/.test(e.type))
			return false;
		if (e.localName !== 'input' && e.localName !== 'textarea')
			return false;
		if (e.value.trim() === '' || e.value === e.defaultValue)
			return false;
		return !(e.localName === 'input' && (e.closest('[role=search]') ||
			[e.name, e.id, e.placeholder, e.getAttribute('aria-label')].some(s => s && search.test(s))));
	};
	const look = root => {
		for (const e of root.querySelectorAll('*')) {
			if (written(e))
				return true;
			if (e.shadowRoot && look(e.shadowRoot))
				return true;
			if (e.localName === 'iframe') {
				let inside = null;
				try { inside = e.contentDocument; } catch (_) {}
				if (inside ? look(inside) : root.activeElement === e)
					return true;
			}
		}
		return false;
	};
	return look(document);
})())";
