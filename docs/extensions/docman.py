import re

from docutils import nodes
from sphinx import addnodes
from sphinx.util.nodes import split_explicit_title
from htc_helpers import warn

MAN_PAGE_DIR = '/man-pages/'

_SECTION_RE = re.compile(r'^(.*)\((\d+)\)$')

def docman_role(name, rawtext, text, lineno, inliner, options={}, content=[]):
    """
    Role that emits a :doc: cross-reference for HTML builders and a
    :manpage: node for man-page builders.

    Usage::

        :docman:`condor_submit`           -> doc link / condor_submit(1)
        :docman:`condor_submit(5)`        -> doc link / condor_submit(5)
        :docman:`title <condor_submit(5)>` -> explicit title in both outputs

    Links to other parts of the manual, which are not included in man-page
    builds and so are displayed there as just the title in italics::

        :docman:`title </classads/index>`          -> link to a page
        :docman:`title </classads/index:section>`  -> link to a section of a page
        :docman:`title <ref:label>`                -> link to an explicit label

    A /man-pages/ page is still displayed as condor_submit(1) in a man page.
    """
    env = inliner.document.settings.env
    is_man = env.app.builder.name == 'man'
    has_title, title, target = split_explicit_title(text)

    # Find the label if the target is a section or an explicit label.
    # Section labels are created by sphinx.ext.autosectionlabel, and
    # are the page (without the leading /) and section title.
    label = None
    if target.startswith('ref:'):
        label = target[len('ref:'):]
    elif target.startswith('/') and ':' in target:
        label = target[1:]

    if not has_title and (label or (is_man and target.startswith('/') and not target.startswith(MAN_PAGE_DIR))):
        warn(f"{env.docname}:{lineno} | docman target '{target}' needs a title to display in man pages")

    if label:
        if is_man:
            return [nodes.emphasis(rawtext, title)], []
        # Labels are stored in lowercase with normalized whitespace
        ref = addnodes.pending_xref(rawtext,
                                    reftype='ref',
                                    refdomain='std',
                                    reftarget=' '.join(label.lower().split()),
                                    refexplicit=has_title,
                                    refwarn=True)
        ref += nodes.inline(rawtext, title, classes=['xref', 'std', 'std-ref'])
        return [ref], []

    # Strip optional section number from target
    section = "1"
    doc_target = target
    m = _SECTION_RE.match(target)
    if m:
        doc_target, section = m.group(1), m.group(2)

    display = title if has_title else doc_target

    if is_man:
        # Any page in the man page directory is a man page
        if doc_target.startswith(MAN_PAGE_DIR):
            doc_target = doc_target[len(MAN_PAGE_DIR):]

        # A path is a page in some other part of the manual, which is not
        # included in man-page builds, so there is nothing to refer to.
        if '/' in doc_target:
            return [nodes.emphasis(rawtext, display)], []

        manpage_ref = f"{doc_target}({section})"
        node = addnodes.manpage(rawtext, manpage_ref,
                                manpage=doc_target,
                                section=section)
        return [node], []

    # HTML and all other builders: emit a pending :doc: cross-reference
    ref = addnodes.pending_xref(rawtext,
                                reftype='doc',
                                refdomain='std',
                                reftarget=doc_target,
                                refexplicit=has_title)
    ref += nodes.inline(rawtext, display, classes=['xref', 'doc'])
    return [ref], []


def setup(app):
    app.add_role('docman', docman_role)
    return {'parallel_read_safe': True, 'parallel_write_safe': True}
