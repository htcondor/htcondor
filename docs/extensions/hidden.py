import os

from docutils.parsers.rst import Directive
from docutils.parsers.rst import directives

from htc_helpers import warn

HIDE_ENV_VAR = "SPHINX_HIDE_HIDDEN_SECTIONS"

class HiddenSection(Directive):
    """Custom directive to hide documentation in offical build but not local"""
    optional_arguments = 1 # Allow a specified version history to no longer be hidden
    has_content = True # Allow additional content (to hide)
    option_spec = {"comment" : directives.flag} # Allow :comment: option to always hide

    # Note returns list[nodes.Node]
    def run(self) -> list:
        """Execute this directive"""
        if "comment" in self.options:
            return []

        # Get Sphinx BuildEnvironment for later information
        env = self.state.document.settings.env

        # Check the current release versrion against labeled release version
        if len(self.arguments) > 0:
            RELEASE_VERSION = tuple(int(x) for x in env.config.release.split("."))
            version = tuple(int(x) for x in self.arguments[0].split("."))
            if version <= RELEASE_VERSION:
                warn(f"{env.docname}:{self.lineno} | Hidden section labeled for v{self.arguments[0]} release... currently v{env.config.release}")

        # Check if we should actually parse the contents for display or hide
        if os.getenv(HIDE_ENV_VAR, "False") not in ["True", "true", "1"]:
            # Parse the contents as if they were written directly in the page (like
            # the include directive does) rather than into a separate node, because
            # section headings can only be used in the former.
            source, _ = self.state_machine.get_source_and_line(self.lineno)
            self.state_machine.insert_input(self.content, source)

        return []

def setup(app):
    """Setup sphinx to know of this directive"""
    app.add_directive('hidden', HiddenSection)
