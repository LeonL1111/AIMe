"""Check local-only defaults without building, creating versions or accessing GitHub."""
import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

import aime


def main():
    aime.BUILD.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='aime-workflow-', dir=aime.BUILD) as temporary:
        with patch.object(aime, 'BUILD', Path(temporary)):
            for action in ('version', 'build', 'sync'):
                with patch.object(sys, 'argv', ['aime.py', action, '--version', 'v99.0']), \
                        patch.object(aime, 'create_version') as create, \
                        patch.object(aime, 'build') as build, \
                        patch.object(aime, 'sync') as sync:
                    aime.main()
                    if action == 'version':
                        create.assert_called_once_with('v99.0', None)
                        build.assert_not_called()
                        sync.assert_not_called()
                    elif action == 'build':
                        build.assert_called_once_with()
                        create.assert_not_called()
                        sync.assert_not_called()
                    else:
                        sync.assert_called_once_with(aime.ROOT / 'versions/v99.0')
                        build.assert_not_called()
                        create.assert_not_called()
    with patch.object(aime, 'read', return_value={'repository': None}), \
            patch.object(aime, 'require_private') as remote_check:
        try:
            aime.sync(aime.ROOT / 'versions/v2.0')
        except ValueError as error:
            assert str(error) == 'GitHub repository is not configured for this workspace'
        else:
            raise AssertionError('Unconfigured workspace must reject sync')
        remote_check.assert_not_called()
    with patch.object(aime, 'read', side_effect=[
            {'repository': 'configured/project'},
            {'repository': 'other/project', 'version': 'v2.0'}]), \
            patch.object(aime, 'require_private') as remote_check:
        try:
            aime.sync(aime.ROOT / 'versions/v2.0')
        except ValueError as error:
            assert str(error) == 'Version repository does not match this workspace'
        else:
            raise AssertionError('Mismatched version repository must reject sync')
        remote_check.assert_not_called()
    print('Workflow checks passed: version/build stay local; only explicit sync uploads.')


if __name__ == '__main__':
    main()
